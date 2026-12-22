'use strict';

// Map units: the HTML map viewport is 320 x 200 CSS pixels. Frames are stored in these units.
let MAP_W = 320, MAP_H = 200;
const MIN_SIZE = 3;
const PALETTE = ['#3fd8ff', '#ff4fd8', '#5dff8a', '#ffb347', '#a98bff', '#ff5a5a', '#f4f35e', '#4f8bff'];

const host = window.chrome && window.chrome.webview;
const $ = (id) => document.getElementById(id);

const state = {
  modules: [],          // {id, name, leds:[[u,v,name]], def:{x,y,w,h,rot}, color}
  rects: {},            // id -> {x,y,w,h,rot, crop?:[left,top,right,bottom] share of the module's u/v square}
  status: {},           // id -> {ok,msg}
  ledColors: {},        // id -> 'rrggbb...'
  preset: null,
  selected: null,
  cropping: null,       // id of the frame whose handles crop instead of resize
  speed: 1,             // of an animated map (Map tab), 0.25–4
  colors: {},           // the map's colours changed by the user: id -> {role: '#rrggbb'}
  mapInfo: null,        // what the map lets the user set: {animated, palette: [{id, name, area, colors: [[role, '#rrggbb']], cells}]}
};

function send(cmd, extra = {}) {
  if (host) host.postMessage({ cmd, ...extra });
}

// Tells the host that a styled frame is on screen, so it can uncloak the window without a flash.
function reportShown() {
  requestAnimationFrame(() => requestAnimationFrame(() => send('shown')));
}

// ---------- geometry ----------

// A frame is {x, y, w, h} unrotated (w along the device's u axis), turned clockwise by rot degrees about its centre.
const round1 = (v) => Math.round(v * 10) / 10;
const norm360 = (a) => { const r = round1(((a % 360) + 360) % 360); return r >= 360 ? 0 : r; };
const maxSize = () => Math.hypot(MAP_W, MAP_H);

// A crop keeps part of the module's u/v square: the frame shows that part, LEDs outside it stay dark.
const FULL_CROP = [0, 0, 1, 1];
const cropOf = (r) => r.crop || FULL_CROP;
const isCut = (c, u, v) => u < c[0] - 1e-4 || u > c[2] + 1e-4 || v < c[1] - 1e-4 || v > c[3] + 1e-4;

// Rounded crop, or null when nothing is cut away.
function cleanCrop(c) {
  const k = c.map((v) => Math.round(v * 10000) / 10000);
  return k[0] <= 0 && k[1] <= 0 && k[2] >= 1 && k[3] >= 1 ? null : k;
}

function copyRect(r) {
  const o = { x: r.x, y: r.y, w: r.w, h: r.h, rot: r.rot || 0 };
  if (r.crop) o.crop = [...r.crop];
  return o;
}

// Half width and half height of the turned frame's axis-aligned outline.
function outline(r) {
  const a = (r.rot || 0) * Math.PI / 180, c = Math.abs(Math.cos(a)), s = Math.abs(Math.sin(a));
  return { ex: (r.w * c + r.h * s) / 2, ey: (r.w * s + r.h * c) / 2 };
}

// The outline stays on the map; an outline longer than the map covers it.
function clampRect(r) {
  r.w = Math.max(MIN_SIZE, Math.min(maxSize(), r.w));
  r.h = Math.max(MIN_SIZE, Math.min(maxSize(), r.h));
  const { ex, ey } = outline(r);
  const keep = (c, e, size) => Math.max(Math.min(e, size - e), Math.min(Math.max(e, size - e), c));
  const cx = keep(r.x + r.w / 2, ex, MAP_W), cy = keep(r.y + r.h / 2, ey, MAP_H);
  r.x = cx - r.w / 2;
  r.y = cy - r.h / 2;
  return r;
}

function fitsMap(r) {
  const { ex, ey } = outline(r), cx = r.x + r.w / 2, cy = r.y + r.h / 2, e = 0.01;
  return cx - ex >= -e && cx + ex <= MAP_W + e && cy - ey >= -e && cy + ey <= MAP_H + e;
}

// Moves the dragged sides by (lx, ly) in the frame's own axes; the opposite sides stay where they are.
function resizeRect(r0, mode, lx, ly) {
  let l = -r0.w / 2, rr = r0.w / 2, t = -r0.h / 2, b = r0.h / 2;
  if (mode.includes('w')) l = Math.min(rr - MIN_SIZE, Math.max(rr - maxSize(), l + lx));
  if (mode.includes('e')) rr = Math.max(l + MIN_SIZE, Math.min(l + maxSize(), rr + lx));
  if (mode.includes('n')) t = Math.min(b - MIN_SIZE, Math.max(b - maxSize(), t + ly));
  if (mode.includes('s')) b = Math.max(t + MIN_SIZE, Math.min(t + maxSize(), b + ly));
  const a = (r0.rot || 0) * Math.PI / 180, c = Math.cos(a), s = Math.sin(a);
  const ox = (l + rr) / 2, oy = (t + b) / 2, w = rr - l, h = b - t;
  const cx = r0.x + r0.w / 2 + ox * c - oy * s, cy = r0.y + r0.h / 2 + ox * s + oy * c;
  return { x: cx - w / 2, y: cy - h / 2, w, h, rot: r0.rot || 0 };
}

// Largest share (0..1) of a resize step that keeps a frame on the map, when it was on the map before.
function fitShare(r0, mode, lx, ly) {
  if (!fitsMap(r0) || fitsMap(resizeRect(r0, mode, lx, ly))) return 1;
  let lo = 0, hi = 1;
  for (let i = 0; i < 14; i++) {
    const mid = (lo + hi) / 2;
    if (fitsMap(resizeRect(r0, mode, lx * mid, ly * mid))) lo = mid; else hi = mid;
  }
  return lo;
}

// ---------- stage sizing ----------

// The map keeps its 320:200 shape, as large as the window allows. The dock (the devices, or the map's settings)
// goes beside it or under it, whichever leaves the map larger; both tabs share it, so the map never moves.
const DOCK_W = 200, DOCK_GAP = 10, PAD_X = 8, PAD_Y = 14;

function layoutStage() {
  const content = $('content'), box = $('stageBox');
  const W = content.clientWidth, H = content.clientHeight;
  if (!W || !H) return;
  const ratio = MAP_W / MAP_H;
  content.style.setProperty('--dock-w', DOCK_W + 'px');
  const beside = Math.min(W - 2 * PAD_X - DOCK_GAP - DOCK_W, (H - 2 * PAD_Y) * ratio);
  content.classList.remove('side');
  content.classList.add('bottom');
  const dockH = Math.max($('devicesPane').offsetHeight, $('mapPane').offsetHeight);
  const under = Math.min(W - 2 * PAD_X, (H - 2 * PAD_Y - dockH) * ratio);
  const side = beside >= under;
  content.classList.toggle('side', side);
  content.classList.toggle('bottom', !side);
  const w = Math.max(100, Math.floor(side ? beside : under));
  box.style.width = w + 'px';
  box.style.height = Math.max(60, Math.floor(w / ratio)) + 'px';
  try { renderSwatches(); } catch (err) { /* before the script has set up the Map tab */ }  // rows may no longer fit
}

function unitsPerPx() {
  return MAP_W / $('stage').clientWidth;
}

// ---------- frames ----------

// Resize cursors follow the frame's turn; a handle's direction is measured clockwise from "east".
const HANDLE_DIR = { e: 0, se: 45, s: 90, sw: 135, w: 180, nw: 225, n: 270, ne: 315 };
const RESIZE_CURSORS = ['ew-resize', 'nwse-resize', 'ns-resize', 'nesw-resize'];

// The elements of each module's frame, kept from buildFrames: a redraw (every pointer move of a drag, every picture
// of the map) goes straight to them instead of searching the page, and leaves alone what it has already set.
let dom = {};  // id -> {el, tag, whole, dots, handles, cropBtn, rot, crop, hex, cols}

function buildFrames() {
  const overlay = $('overlay');
  overlay.innerHTML = '';
  dom = {};
  const tags = [];
  for (const m of state.modules) {
    const el = document.createElement('div');
    el.className = 'frame';
    el.dataset.id = m.id;
    el.style.setProperty('--c', m.color);

    const whole = document.createElement('div');  // the uncropped frame, shown while cropping
    whole.className = 'whole';
    el.append(whole);
    const dots = [], handles = [];
    for (let i = 0; i < m.leds.length; i++) {
      const d = document.createElement('div');
      d.className = 'led';
      el.append(d);
      dots.push(d);
    }
    for (const dir of Object.keys(HANDLE_DIR)) {
      const h = document.createElement('div');
      h.className = 'handle';
      h.dataset.d = dir;
      h.addEventListener('pointerdown', (e) => startDrag(e, m.id, dir));
      el.append(h);
      handles.push(h);
    }
    // Just outside each corner the pointer turns the frame.
    for (const corner of ['nw', 'ne', 'se', 'sw']) {
      const z = document.createElement('div');
      z.className = 'rot';
      z.dataset.c = corner;
      z.addEventListener('pointerdown', (e) => startDrag(e, m.id, 'rotate'));
      el.append(z);
    }
    el.addEventListener('pointerdown', (e) => startDrag(e, m.id, 'move'));
    el.title = m.name;
    overlay.append(el);

    // The label stays level above the turned frame, so it is not a child of it.
    const tag = document.createElement('div');
    tag.className = 'tag';
    tag.dataset.id = m.id;
    tag.style.setProperty('--c', m.color);
    const label = document.createElement('span');
    label.className = 'label';
    label.textContent = m.name;
    const tagButton = (text, title, action) => {
      const b = document.createElement('button');
      b.textContent = text;
      b.title = title;
      b.tabIndex = -1;
      b.addEventListener('pointerdown', (e) => e.stopPropagation());
      b.addEventListener('click', (e) => { e.stopPropagation(); select(m.id); action(); });
      return b;
    };
    const cropBtn = tagButton('✂', 'Crop (C)', () => toggleCrop(m.id));
    cropBtn.classList.add('crop');
    tag.append(label, tagButton('✎', 'Rename (F2)', () => renameModule(m.id)), cropBtn,
               tagButton('⟳', 'Rotate 90° (R)', () => rotate(m.id)));
    tag.addEventListener('pointerdown', (e) => startDrag(e, m.id, 'move'));
    tag.addEventListener('dblclick', () => renameModule(m.id));
    tags.push(tag);
    dom[m.id] = { el, tag, whole, dots, handles, cropBtn, rot: null, crop: null, hex: null, cols: [] };
  }
  overlay.append(...tags);
  renderFrames();
}

function renderFrame(m) {
  const d = dom[m.id];
  if (!d) return;
  const { el, tag } = d;
  const r = state.rects[m.id] || m.def;
  const rot = r.rot || 0;
  el.style.left = (r.x / MAP_W * 100) + '%';
  el.style.top = (r.y / MAP_H * 100) + '%';
  el.style.width = (r.w / MAP_W * 100) + '%';
  el.style.height = (r.h / MAP_H * 100) + '%';
  el.style.transform = rot ? `rotate(${rot}deg)` : '';
  if (d.rot !== rot) {  // the resize cursors follow the turn
    d.rot = rot;
    for (const h of d.handles) {
      h.style.cursor = RESIZE_CURSORS[Math.round(norm360(HANDLE_DIR[h.dataset.d] + rot) / 45) % 4];
    }
  }
  el.classList.toggle('selected', state.selected === m.id);
  el.classList.toggle('cropping', state.cropping === m.id);
  el.classList.toggle('disabled', !m.on);
  const st = state.status[m.id];
  el.classList.toggle('offline', !(st && st.ok));

  // LEDs keep their place on the module's u/v square; the frame shows the cropped part of it. They move inside
  // the frame only when the crop changes, not when the frame is moved, stretched or turned.
  const c = cropOf(r), cw = c[2] - c[0], ch = c[3] - c[1];
  const cropKey = c.join();
  if (d.crop !== cropKey) {
    d.crop = cropKey;
    const whole = d.whole, dots = d.dots;
    whole.style.left = (-c[0] / cw * 100) + '%';
    whole.style.top = (-c[1] / ch * 100) + '%';
    whole.style.width = (100 / cw) + '%';
    whole.style.height = (100 / ch) + '%';
    m.leds.forEach(([u, v], i) => {
      dots[i].style.left = ((u - c[0]) / cw * 100) + '%';
      dots[i].style.top = ((v - c[1]) / ch * 100) + '%';
      dots[i].classList.toggle('cut', isCut(c, u, v));
    });
  }

  const { ex, ey } = outline(r), cx = r.x + r.w / 2, cy = r.y + r.h / 2;
  const below = cy - ey < 14;
  tag.style.left = ((cx - ex) / MAP_W * 100) + '%';
  tag.style.setProperty('--fw', (2 * ex / MAP_W * 100) + '%');
  tag.style.top = ((below ? cy + ey : cy - ey) / MAP_H * 100) + '%';
  tag.classList.toggle('below', below);
  tag.classList.toggle('disabled', !m.on);
  d.cropBtn.classList.toggle('on', state.cropping === m.id);
}

// All frames, or only the one being edited (`only`: its id): a drag, a nudge or a turn changes no other frame and
// nothing of the Map tab's colour buttons.
function renderFrames(only) {
  if (only !== undefined) {
    const m = moduleById(only);
    if (m) renderFrame(m);
    renderLedColors();
    return;
  }
  for (const m of state.modules) renderFrame(m);
  renderLedColors();
  renderSwatches();
}

function tagEl(id) {
  return dom[id] ? dom[id].tag : null;
}

// Only the LEDs whose colour has changed since the last picture are touched.
function renderLedColors() {
  for (const m of state.modules) {
    const d = dom[m.id];
    if (!d) continue;
    const hex = state.ledColors[m.id] || '';
    if (hex === d.hex) continue;
    d.hex = hex;
    const dots = d.dots, cols = d.cols;
    for (let i = 0; i < dots.length; i++) {
      const c = hex.length >= (i + 1) * 6 ? hex.substr(i * 6, 6) : '';
      if (c === cols[i]) continue;
      cols[i] = c;
      dots[i].style.background = c ? '#' + c : 'transparent';
    }
  }
}

function frameEl(id) {
  return dom[id] ? dom[id].el : null;
}

function select(id) {
  state.selected = id;
  if (state.cropping && state.cropping !== id) setCropping(null);
  for (const el of document.querySelectorAll('.frame')) el.classList.toggle('selected', el.dataset.id === id);
}

// Crop mode: the frame's handles cut it instead of stretching it. C or ✂ toggles it; Enter, Esc or
// choosing another frame ends it.
function setCropping(id) {
  state.cropping = id;
  for (const el of document.querySelectorAll('.frame')) el.classList.toggle('cropping', el.dataset.id === id);
  for (const t of document.querySelectorAll('.tag')) t.querySelector('button.crop').classList.toggle('on', t.dataset.id === id);
}

function toggleCrop(id) {
  if (state.cropping === id) { setCropping(null); return; }
  select(id);
  setCropping(id);
}

// Layout as sent to the host and kept in the undo history: rounded frames plus the map path.
function snapshot() {
  const rects = {};
  for (const m of state.modules) {
    const r = state.rects[m.id] || m.def;
    rects[m.id] = { x: round1(r.x), y: round1(r.y), w: round1(r.w), h: round1(r.h), rot: norm360(r.rot || 0) };
    const c = r.crop && cleanCrop(r.crop);
    if (c) rects[m.id].crop = c;
  }
  return { rects, map: state.preset ? state.preset.map : '', speed: state.speed, colors: normColors(state.colors) };
}
const snapKey = (s) => JSON.stringify(s);

let sendTimer = null;
function sendLayout(dirty, map) {
  clearTimeout(sendTimer);
  const s = snapshot();
  const msg = { modules: s.rects, speed: s.speed, colors: s.colors, dirty };
  if (map !== undefined) msg.map = map;
  send('layout', msg);
}

// During an edit: the host follows the frames live; the exact unsaved state is settled by commit().
function layoutChanged(now = false) {
  clearTimeout(sendTimer);
  if (now) sendLayout(true); else sendTimer = setTimeout(() => sendLayout(true), 40);
  setDirty(true);
}

// ---------- undo / redo ----------

// One entry per finished edit: a drag, a rotation, a series of arrow-key nudges, a map choice.
const hist = { past: [], future: [], cur: null, saved: '' };
const HIST_MAX = 200;
let nudgeTimer = null;

function resetHistory() {
  hist.past = [];
  hist.future = [];
  hist.cur = snapshot();
  hist.saved = snapKey(hist.cur);
  updateUndoButtons();
}

function syncDirty(map) {
  const dirty = snapKey(hist.cur) !== hist.saved;
  sendLayout(dirty, map);
  setDirty(dirty);
  updateUndoButtons();
}

function commit() {
  clearTimeout(nudgeTimer);
  nudgeTimer = null;
  const s = snapshot();
  if (hist.cur && snapKey(s) !== snapKey(hist.cur)) {
    hist.past.push(hist.cur);
    if (hist.past.length > HIST_MAX) hist.past.shift();
    hist.future = [];
    hist.cur = s;
  }
  syncDirty();
}

function restore(s) {
  for (const id in s.rects) state.rects[id] = copyRect(s.rects[id]);
  state.speed = s.speed || 1;
  state.colors = normColors(s.colors);
  renderFrames();
  renderMapPanel();
  syncDirty(state.preset && s.map !== state.preset.map ? s.map : undefined);
}

function undo() {
  if (nudgeTimer) commit();
  if (drag || !hist.past.length) return;
  hist.future.push(hist.cur);
  hist.cur = hist.past.pop();
  restore(hist.cur);
}

function redo() {
  if (nudgeTimer) commit();
  if (drag || !hist.future.length) return;
  hist.past.push(hist.cur);
  hist.cur = hist.future.pop();
  restore(hist.cur);
}

function updateUndoButtons() {
  $('undoBtn').disabled = !hist.past.length && !nudgeTimer;
  $('redoBtn').disabled = !hist.future.length;
}

function save() {
  if (nudgeTimer) commit();
  if (state.preset && state.preset.dirty) send('save');
}

// R and ⟳: a quarter turn about the centre.
function rotate(id) {
  const r = state.rects[id];
  r.rot = norm360((r.rot || 0) + 90);
  clampRect(r);
  renderFrames(id);
  commit();
}

let drag = null;

function mapPoint(e) {
  return [(e.clientX - drag.stage.left) * drag.k, (e.clientY - drag.stage.top) * drag.k];
}

function startDrag(e, id, mode) {
  if (e.button !== 0) return;
  e.preventDefault();
  e.stopPropagation();
  $('stage').focus({ preventScroll: true });  // arrows and R go to the frame, not to a previously focused card
  select(id);
  if (state.cropping === id && mode in HANDLE_DIR) mode = 'crop-' + mode;
  const r = state.rects[id];
  drag = { id, mode, startX: e.clientX, startY: e.clientY, r0: copyRect(r), k: unitsPerPx(), moved: false,
           stage: $('stage').getBoundingClientRect() };
  if (mode === 'rotate') {
    const [px, py] = mapPoint(e);
    drag.a0 = Math.atan2(py - (r.y + r.h / 2), px - (r.x + r.w / 2));
  }
  e.currentTarget.setPointerCapture(e.pointerId);
  e.currentTarget.addEventListener('pointermove', onDragMove);
  e.currentTarget.addEventListener('pointerup', onDragEnd, { once: true });
  e.currentTarget.addEventListener('pointercancel', onDragEnd, { once: true });
}

function onDragMove(e) {
  if (!drag) return;
  const dx = (e.clientX - drag.startX) * drag.k;
  const dy = (e.clientY - drag.startY) * drag.k;
  if (!drag.moved && Math.abs(dx) + Math.abs(dy) < 0.3) return;
  drag.moved = true;
  const r0 = drag.r0;
  const r = state.rects[drag.id];
  if (drag.mode === 'move') {
    r.x = r0.x + dx;
    r.y = r0.y + dy;
    clampRect(r);
  } else if (drag.mode === 'rotate') {
    // About the centre; with Shift in whole steps of 45° from zero, not from the angle the turn started at.
    const [px, py] = mapPoint(e);
    const a = Math.atan2(py - (r0.y + r0.h / 2), px - (r0.x + r0.w / 2));
    let rot = (r0.rot || 0) + (a - drag.a0) * 180 / Math.PI;
    if (e.shiftKey) rot = Math.round(rot / 45) * 45;
    r.rot = norm360(rot);
    showAngle(e, r.rot);
  } else if (drag.mode.startsWith('crop-')) {
    // The dragged side cuts the frame (or uncovers what was cut, up to the whole module); LEDs stay put.
    const dir = drag.mode.slice(5);
    const a = (r0.rot || 0) * Math.PI / 180, c = Math.cos(a), s = Math.sin(a);
    const lx = dx * c + dy * s, ly = -dx * s + dy * c;
    const c0 = cropOf(r0);
    const fw = r0.w / (c0[2] - c0[0]), fh = r0.h / (c0[3] - c0[1]);  // size of the uncropped frame
    let [L, T, R, B] = c0;
    if (dir.includes('w')) L = Math.max(0, Math.min(R - MIN_SIZE / fw, c0[0] + lx / fw));
    if (dir.includes('e')) R = Math.min(1, Math.max(L + MIN_SIZE / fw, c0[2] + lx / fw));
    if (dir.includes('n')) T = Math.max(0, Math.min(B - MIN_SIZE / fh, c0[1] + ly / fh));
    if (dir.includes('s')) B = Math.min(1, Math.max(T + MIN_SIZE / fh, c0[3] + ly / fh));
    const mx = dir.includes('w') ? (L - c0[0]) * fw : dir.includes('e') ? (R - c0[2]) * fw : 0;
    const my = dir.includes('n') ? (T - c0[1]) * fh : dir.includes('s') ? (B - c0[3]) * fh : 0;
    Object.assign(r, resizeRect(r0, dir, mx, my));
    const crop = cleanCrop([L, T, R, B]);
    if (crop) r.crop = crop; else delete r.crop;
  } else {
    const a = (r0.rot || 0) * Math.PI / 180, c = Math.cos(a), s = Math.sin(a);
    let lx = dx * c + dy * s, ly = -dx * s + dy * c;  // the pointer's travel in the frame's own axes
    lx *= fitShare(r0, drag.mode, lx, 0);
    ly *= fitShare(resizeRect(r0, drag.mode, lx, 0), drag.mode, 0, ly);
    Object.assign(r, resizeRect(r0, drag.mode, lx, ly));
  }
  renderFrames(drag.id);
  layoutChanged();
}

function onDragEnd(e) {
  e.currentTarget.removeEventListener('pointermove', onDragMove);
  $('angle').classList.add('hidden');
  const moved = drag && drag.moved;
  drag = null;
  if (moved) commit();
}

function showAngle(e, rot) {
  const badge = $('angle');
  badge.textContent = (Number.isInteger(rot) ? rot : rot.toFixed(1)) + '°';
  badge.style.left = (e.clientX + 18) + 'px';
  badge.style.top = (e.clientY + 18) + 'px';
  badge.classList.remove('hidden');
}

// ---------- devices ----------

function renderStatus() {
  const bar = $('modules');
  if (bar.childElementCount !== state.modules.length) {
    bar.innerHTML = '';
    for (const m of state.modules) {
      const chip = document.createElement('div');
      chip.className = 'chip';
      chip.dataset.id = m.id;
      chip.style.setProperty('--c', m.color);
      chip.innerHTML = '<span class="swatch"></span><span class="name"></span><span class="dot"></span><span class="msg"></span>';
      // On/off is kept by the host for all presets; a switched-off module is dark and has no frame on the map.
      chip.addEventListener('click', () => {
        const cur = moduleById(m.id);
        send('enable', { id: m.id, on: !cur.on });
      });
      chip.addEventListener('pointerenter', () => highlight(m.id, true));
      chip.addEventListener('pointerleave', () => highlight(m.id, false));
      bar.append(chip);
    }
  }
  for (const chip of bar.children) {
    const m = moduleById(chip.dataset.id);
    const st = state.status[m.id] || { ok: false, msg: '…' };
    chip.querySelector('.name').textContent = m.name;
    chip.classList.toggle('off', !m.on);
    chip.classList.toggle('ok', m.on && !!st.ok);
    chip.classList.toggle('bad', m.on && !st.ok);
    chip.querySelector('.msg').textContent = !m.on ? 'off' : st.ok ? '' : st.msg;
    chip.title = !m.on ? 'Off' : st.ok ? 'Working' : st.msg;
  }
  renderFrames();
}

const moduleById = (id) => state.modules.find((x) => x.id === id);

// A frame and its label lit up from a device chip or a zone of the Map tab.
function highlight(id, on) {
  const el = frameEl(id), tag = tagEl(id);
  if (el) el.classList.toggle('hl', on);
  if (tag) tag.classList.toggle('hl', on);
}

function applyDisabled(ids) {
  for (const m of state.modules) m.on = !ids.includes(m.id);
  const sel = state.selected && moduleById(state.selected);
  if (state.selected && !(sel && sel.on)) state.selected = null;
  renderStatus();
}

// ---------- presets ----------

function setDirty(d) {
  if (state.preset) state.preset.dirty = d;
  $('dirtyMark').classList.toggle('on', !!d);
  $('saveBtn').disabled = !d;
  const active = $('presetList').querySelector('.preset.active');
  if (active) active.classList.toggle('modified', !!d);
}

// Marks a preset whose map lets its colours be set.
const PALETTE_ICON = '<svg class="picon" viewBox="0 0 16 16" aria-hidden="true"><path d="M8 8L6.19 1.24A7 7 0 0 1 9.81 1.24z" fill="#f8e71c"/><path d="M8 8L9.81 1.24A7 7 0 0 1 12.95 3.05z" fill="#8ccf3f"/><path d="M8 8L12.95 3.05A7 7 0 0 1 14.76 6.19z" fill="#15a34a"/><path d="M8 8L14.76 6.19A7 7 0 0 1 14.76 9.81z" fill="#0ea5d6"/><path d="M8 8L14.76 9.81A7 7 0 0 1 12.95 12.95z" fill="#1d6fc4"/><path d="M8 8L12.95 12.95A7 7 0 0 1 9.81 14.76z" fill="#2e3a8c"/><path d="M8 8L9.81 14.76A7 7 0 0 1 6.19 14.76z" fill="#6b2fa0"/><path d="M8 8L6.19 14.76A7 7 0 0 1 3.05 12.95z" fill="#a8247a"/><path d="M8 8L3.05 12.95A7 7 0 0 1 1.24 9.81z" fill="#d62d4f"/><path d="M8 8L1.24 9.81A7 7 0 0 1 1.24 6.19z" fill="#e8402a"/><path d="M8 8L1.24 6.19A7 7 0 0 1 3.05 3.05z" fill="#f47c20"/><path d="M8 8L3.05 3.05A7 7 0 0 1 6.19 1.24z" fill="#fbb41a"/></svg>';

function renderPresetList(p) {
  const list = $('presetList');
  const names = p.presets.slice();
  if (!names.includes(p.name)) names.push(p.name);
  const maps = p.presetMaps || {}, colours = p.presetColours || [];
  // Rebuild only when the set of names changed: a card under a pressed pointer must stay the same node.
  if ([...list.children].map((b) => b.dataset.name).join('\n') !== names.join('\n')) {
    const focused = document.activeElement && document.activeElement.closest('#presetList') ? document.activeElement.dataset.name : null;
    const scroll = list.scrollTop;
    list.innerHTML = '';
    for (const n of names) {
      const b = document.createElement('button');
      b.className = 'preset';
      b.dataset.name = n;
      b.innerHTML = '<span class="pname"></span><span class="pdot"></span>' + PALETTE_ICON + '<span class="pmap"></span>';
      b.querySelector('.pname').textContent = n;
      b.title = n;
      b.addEventListener('click', () => loadPreset(n));
      list.append(b);
    }
    list.scrollTop = scroll;
    const again = focused && list.querySelector(`.preset[data-name="${CSS.escape(focused)}"]`);
    if (again) again.focus();
  }
  for (const b of list.children) {
    const n = b.dataset.name;
    b.classList.toggle('active', n === p.name);
    b.classList.toggle('modified', n === p.name && !!p.dirty);
    b.querySelector('.pmap').textContent = (n === p.name ? p.mapName : maps[n]) || 'no map';
    b.classList.toggle('colours', colours.includes(n));
  }
  $('presetCount').textContent = names.length;
  $('deletePresetBtn').disabled = !p.presets.includes(p.name) || p.presets.length < 2;
}

async function loadPreset(name) {
  if (state.preset && name === state.preset.name) return;
  if (state.preset && state.preset.dirty) {
    const ok = await ask('Unsaved changes', `Changes to "${state.preset.name}" will be lost.`, false, '', 'Discard');
    if (!ok) return;
  }
  send('load', { name });
}

let savingAs = null;  // a "New preset" keeps its undo history under the new name

function applyPreset(p) {
  const renamed = savingAs === p.name;
  if (renamed) savingAs = null;
  const switched = !renamed && (!state.preset || state.preset.name !== p.name);
  state.preset = p;
  renderPresetList(p);
  $('presetName').textContent = p.name;
  $('presetName').title = p.name;
  const mn = $('mapName');
  mn.querySelector('.text').textContent = p.mapName || 'Choose…';
  mn.title = p.map || 'Choose HTML map';
  mn.classList.toggle('missing', !!p.mapMissing);
  const empty = $('empty');
  empty.textContent = p.mapMissing ? 'Map file not found: ' + p.map : 'No map';
  empty.classList.toggle('hidden', !!p.map && !p.mapMissing);
  if (switched || !drag) {
    for (const m of state.modules) {
      state.rects[m.id] = copyRect(p.modules[m.id] || m.def);
    }
  }
  if (switched) state.cropping = null;
  if (switched || !hist.cur) {
    state.speed = p.speed || 1;
    state.colors = normColors(p.colors);
  }
  setDirty(p.dirty);
  renderFrames();
  renderMapPanel();
  if (switched || !hist.cur) {
    const loaded = !hist.cur;
    resetHistory();
    // The page was loaded again while the host held unsaved changes: what it shows is not what is on disk, so
    // going back to it by undo must not count as saved.
    if (loaded && p.dirty) hist.saved = '';
  } else if (p.map !== hist.cur.map) {
    commit();  // a map chosen in the host's file dialog is an undo step too
  } else if (!p.dirty) {  // saved: what is on disk now is the clean state
    const s = snapshot();
    if (snapKey(s) !== snapKey(hist.cur)) {
      hist.past.push(hist.cur);
      hist.future = [];
      hist.cur = s;
    }
    hist.saved = snapKey(hist.cur);
    updateUndoButtons();
  }
}

// ---------- dialog ----------

let modalDone = null;

// Confirmations (no input) start on Cancel, so Enter never discards or replaces by accident.
function ask(title, text, withInput, value = '', okLabel = 'OK') {
  if (modalDone) modalDone(false);
  return new Promise((resolve) => {
    const back = document.activeElement;
    $('modalTitle').textContent = title;
    $('modalText').textContent = text || '';
    $('modalOk').textContent = okLabel;
    const input = $('modalInput');
    input.classList.toggle('hidden', !withInput);
    input.value = value;
    $('modal').classList.remove('hidden');
    if (withInput) { input.focus(); input.select(); } else $('modalCancel').focus();
    modalDone = (ok) => {
      modalDone = null;
      $('modal').classList.add('hidden');
      if (back && back.isConnected) back.focus();
      resolve(ok ? (withInput ? input.value.trim() : true) : null);
    };
  });
}

$('modalOk').addEventListener('click', () => modalDone && modalDone(true));
$('modalCancel').addEventListener('click', () => modalDone && modalDone(false));
$('modal').addEventListener('keydown', (e) => {
  if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); modalDone && modalDone(false); }
  else if (e.key === 'Enter' && e.target.id === 'modalInput') { e.preventDefault(); modalDone && modalDone(true); }
  else if (e.key === 'Tab') {  // keep focus inside the dialog
    const items = [...$('modal').querySelectorAll('input:not(.hidden), button')];
    const i = items.indexOf(document.activeElement);
    const next = items[(i + (e.shiftKey ? items.length - 1 : 1)) % items.length];
    e.preventDefault();
    next.focus();
  }
});
$('modal').addEventListener('pointerdown', (e) => { if (e.target.id === 'modal') e.preventDefault(); });

let toastTimer = null;
function toast(text) {
  const t = $('toast');
  t.textContent = text;
  t.classList.remove('hidden');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => t.classList.add('hidden'), 3500);
}

// Module names are kept by the host for all presets; an empty name returns to the hardware name.
async function renameModule(id) {
  const m = state.modules.find((x) => x.id === id);
  if (!m) return;
  const name = await ask('Rename module', m.name !== m.hardwareName ? m.hardwareName : '', true, m.name, 'Rename');
  if (name === null || name === m.name) return;
  send('rename', { id, name: name.slice(0, 60) });
}

function applyNames(names) {
  for (const m of state.modules) {
    if (!names[m.id]) continue;
    m.name = names[m.id];
    const el = frameEl(m.id);
    if (el) { el.title = m.name; tagEl(m.id).querySelector('.label').textContent = m.name; }
  }
  renderStatus();
  renderMapPanel();
}

async function deletePreset() {
  const p = state.preset;
  if (!p || !p.presets.includes(p.name) || p.presets.length < 2) return;
  const ok = await ask('Delete preset?', `"${p.name}" goes to the Recycle Bin.`, false, '', 'Delete');
  if (ok) send('delete', { name: p.name });
}

async function newPreset() {
  const name = await ask('New preset', 'The current map and frame layout are saved under a new name.', true,
    state.preset ? state.preset.name : '', 'Create');
  if (!name) return;
  if (/[\\/:*?"<>|]/.test(name)) { toast('A name cannot contain \\ / : * ? " < > |'); return; }
  if (state.preset && state.preset.presets.includes(name) && name !== state.preset.name) {
    const ok = await ask('Replace preset?', `"${name}" already exists.`, false, '', 'Replace');
    if (!ok) return;
  }
  if (nudgeTimer) commit();
  savingAs = name;
  send('saveAs', { name });
}

// ---------- frame image ----------

const canvas = $('frame');
const ctx = canvas.getContext('2d');
let imgBusy = false;
const img = new Image();
img.onload = () => {
  if (canvas.width !== img.naturalWidth) { canvas.width = img.naturalWidth; canvas.height = img.naturalHeight; }
  ctx.drawImage(img, 0, 0);
  imgBusy = false;
};
img.onerror = () => { imgBusy = false; };

const fpsEl = $('fps');
let fpsShown = null;

function onFrame(msg) {
  const fps = Math.round(msg.fps);
  if (fps !== fpsShown) { fpsShown = fps; fpsEl.textContent = fps; }
  state.ledColors = msg.leds || {};
  if (!drag) renderLedColors();
  if (!imgBusy && msg.png) {
    imgBusy = true;
    img.src = 'data:image/' + (msg.mime || 'png') + ';base64,' + msg.png;
  }
}

// ---------- host messages ----------

function onMessage(msg) {
  switch (msg.type) {
    case 'init': {
      // The frames are built again (a device was found): a drag in progress has lost the element it held and
      // could never end. It ends here; what it had done stays, as one undo step. The host knows the frame only as
      // it was at the last pause of the pointer, so the frame's place is kept from here.
      const cut = drag && drag.moved
        ? { id: drag.id, rect: copyRect(state.rects[drag.id]), preset: state.preset && state.preset.name } : null;
      drag = null;
      $('angle').classList.add('hidden');
      MAP_W = msg.mapW; MAP_H = msg.mapH;
      brightness = msg.brightness == null ? 100 : msg.brightness;
      renderBright();
      state.modules = msg.modules.map((m, i) => ({ ...m, on: m.on !== false, color: PALETTE[i % PALETTE.length] }));
      state.status = msg.status || {};
      state.mapInfo = msg.mapInfo || null;
      mapPending = !!msg.mapPending;
      buildFrames();
      applyPreset(msg.preset);
      renderStatus();
      applyTab();
      layoutStage();
      reportShown();
      if (cut) {
        if (state.preset && state.preset.name === cut.preset && state.modules.some((m) => m.id === cut.id)) {
          state.rects[cut.id] = cut.rect;
          renderFrames(cut.id);
        }
        commit();
      }
      break;
    }
    case 'reveal': reportShown(); break;
    case 'preset': applyPreset(msg); break;
    case 'status': state.status = msg.modules; renderStatus(); break;
    case 'names': applyNames(msg.names); break;
    case 'disabled': applyDisabled(msg.ids); break;
    case 'frame': onFrame(msg); break;
    case 'mapInfo': onMapInfo(msg.info, !!msg.pending); break;
    case 'error': savingAs = null; toast(msg.text); break;
  }
}

// ---------- wiring ----------

$('saveBtn').addEventListener('click', save);
$('undoBtn').addEventListener('click', undo);
$('redoBtn').addEventListener('click', redo);
$('newPresetBtn').addEventListener('click', newPreset);
$('deletePresetBtn').addEventListener('click', deletePreset);
$('mapName').addEventListener('click', () => send('chooseMap'));

$('presetList').addEventListener('keydown', (e) => {
  if (e.key !== 'ArrowDown' && e.key !== 'ArrowUp') return;
  const items = [...$('presetList').querySelectorAll('.preset')];
  const i = items.indexOf(document.activeElement);
  if (i < 0) return;
  e.preventDefault();
  e.stopPropagation();
  const next = items[Math.max(0, Math.min(items.length - 1, i + (e.key === 'ArrowDown' ? 1 : -1)))];
  next.focus();
  next.scrollIntoView({ block: 'nearest' });
});

$('stage').addEventListener('pointerdown', (e) => {
  if (e.target.id === 'overlay' || e.target.id === 'frame') { $('stage').focus({ preventScroll: true }); select(null); }
});

// Shortcuts use physical keys (e.code) so they work in any keyboard layout.
window.addEventListener('keydown', (e) => {
  if (!$('modal').classList.contains('hidden')) return;
  if (e.ctrlKey && !e.altKey) {
    if (e.code === 'KeyS') { e.preventDefault(); save(); return; }
    if (e.code === 'KeyZ' && !e.shiftKey) { e.preventDefault(); closePicker(); undo(); return; }
    if ((e.code === 'KeyZ' && e.shiftKey) || e.code === 'KeyY') { e.preventDefault(); closePicker(); redo(); return; }
    if (e.code === 'Digit1') { e.preventDefault(); setTab('zones'); return; }
    if (e.code === 'Digit2') { e.preventDefault(); setTab('map'); return; }
  }
  if (e.ctrlKey || e.altKey || e.metaKey) return;
  if (tab === 'map') {
    if (e.code === 'Escape') {
      if (picker.on) { e.preventDefault(); closePicker(true, true); } else if (brush.on) { e.preventDefault(); setBrush(false); }
    } else if (e.code === 'KeyB' && !(e.target.tagName === 'INPUT' && e.target.type === 'text')) {
      e.preventDefault();
      setBrush(!brush.on);
    }
    return;
  }
  const id = state.selected;
  if (!id || !state.rects[id]) return;
  const r = state.rects[id];
  const step = e.shiftKey ? 10 : 1;
  let handled = true;
  switch (e.code) {
    case 'ArrowLeft': r.x -= step; break;
    case 'ArrowRight': r.x += step; break;
    case 'ArrowUp': r.y -= step; break;
    case 'ArrowDown': r.y += step; break;
    case 'KeyR': e.preventDefault(); rotate(id); return;
    case 'KeyC': e.preventDefault(); toggleCrop(id); return;
    case 'F2': e.preventDefault(); renameModule(id); return;
    case 'Enter': if (state.cropping) { e.preventDefault(); setCropping(null); } return;
    case 'Escape': if (state.cropping) setCropping(null); else select(null); return;
    default: handled = false;
  }
  if (handled) {
    e.preventDefault();
    clampRect(r);
    renderFrames(id);
    layoutChanged();
    clearTimeout(nudgeTimer);  // a quick series of nudges is one undo step
    nudgeTimer = setTimeout(commit, 600);
    updateUndoButtons();
  }
});

// ---------- tabs ----------

// Zones: the frames of the devices on the map. Map: what the map itself lets set, its speed and colours.
// A map with nothing to set turns the Map tab off; the choice of tab comes back with the next map that has some.
const TABS = ['zones', 'map'];
let tab = 'zones', wantTab = 'zones';
let mapPending = false;  // the map is loading: what it lets set is not known yet

const hasSettings = () => true;  // the overall brightness is there for every map

function setTab(t) {
  if (!TABS.includes(t) || (t === 'map' && !hasSettings() && !mapPending)) return;
  wantTab = t;
  try { localStorage.setItem('rgboris.tab', t); } catch (err) { /* not kept */ }
  applyTab();
}

function applyTab() {
  const canMap = hasSettings() || mapPending;
  const t = wantTab === 'map' && canMap ? 'map' : 'zones';
  const changed = t !== tab || !document.querySelector('.tab.on');
  tab = t;
  $('tabMap').disabled = !canMap;
  $('tabMap').title = canMap ? 'Map (Ctrl+2)' : 'Map: no settings for this map';
  if (!changed) return;
  document.body.classList.toggle('tab-map', t === 'map');
  for (const b of document.querySelectorAll('.tab')) {
    const on = b.dataset.tab === t;
    b.classList.toggle('on', on);
    b.setAttribute('aria-selected', on ? 'true' : 'false');
  }
  if (t !== 'zones') { setCropping(null); select(null); }
  if (t !== 'map') { setBrush(false); closePicker(); }
  for (const m of state.modules) highlight(m.id, false);
}

// While the next map loads, the last one's settings stay on screen; it then says what it lets set, or nothing.
function onMapInfo(info, pending) {
  if (pending && !info) { mapPending = true; return; }
  mapPending = false;
  state.mapInfo = info || null;
  renderMapPanel();
  applyTab();
}

for (const b of document.querySelectorAll('.tab')) b.addEventListener('click', () => setTab(b.dataset.tab));
$('tabZones').parentElement.addEventListener('keydown', (e) => {
  if (e.key !== 'ArrowLeft' && e.key !== 'ArrowRight') return;
  e.preventDefault();
  e.stopPropagation();
  const next = TABS[(TABS.indexOf(tab) + 1) % TABS.length];
  setTab(next);
  document.querySelector(`.tab[data-tab="${tab}"]`).focus();
});

// ---------- Map tab: speed and colours ----------

// Colours kept in a stable order, so two equal sets compare equal.
function normColors(c) {
  const out = {};
  for (const id of Object.keys(c || {}).sort()) {
    const roles = {};
    for (const r of Object.keys(c[id] || {}).sort()) roles[r] = String(c[id][r]).toLowerCase();
    if (Object.keys(roles).length) out[id] = roles;
  }
  return out;
}

const HEX = /^#[0-9a-f]{6}$/;
const paletteOf = () => (state.mapInfo && state.mapInfo.palette) || [];
function defaultColor(id, role) {
  const z = paletteOf().find((x) => x.id === id), e = z && z.colors.find((c) => c[0] === role);
  return e ? e[1] : '#000000';
}
const colorOf = (id, role) => (state.colors[id] && state.colors[id][role]) || defaultColor(id, role);
const speedText = (s) => s.toFixed(2).replace(/\.?0+$/, '') + '×';

// Sets one colour of a zone: live on the map; `final` makes it an undo step. The map's own colour is not stored.
function setColor(id, role, hex, final) {
  hex = hex.toLowerCase();
  const c = { ...state.colors }, roles = { ...(c[id] || {}) };
  if (hex === defaultColor(id, role)) delete roles[role]; else roles[role] = hex;
  c[id] = roles;
  state.colors = normColors(c);
  renderMapPanel();
  if (final) commit(); else layoutChanged();
}

let sliding = false;

function renderMapPanel() {
  const info = state.mapInfo;
  $('speedBox').classList.toggle('hidden', !(info && info.animated));
  $('brushBtn').classList.toggle('hidden', !paletteOf().length);
  if (!sliding) $('speed').value = String(Math.log2(state.speed));
  $('speedVal').textContent = speedText(state.speed);
  $('resetMapBtn').disabled = state.speed === 1 && !Object.keys(state.colors).length;
  renderSwatches();
}

// Each colour's button sits in the lower right corner of the block of the map it colours, as the map tells where it
// is: a zone's colours together in its corner (in one row when the zone has room for it, else in as few rows as fit
// its width, upwards); a map with a colour a cell puts each button in its own cell's corner. Built again only when
// the palette changes.
function renderSwatches() {
  const layer = $('paint'), pal = paletteOf();
  const shape = JSON.stringify(pal.map((z) => [z.id, z.colors.map((c) => c[0])]));
  // (areas can change with the same shape: positions are set below on every call)
  if (layer.dataset.shape !== shape) {
    if (picker.on && layer.contains(picker.anchor)) closePicker();
    layer.dataset.shape = shape;
    layer.innerHTML = '';
    for (const z of pal) {
      const g = document.createElement('div');
      g.className = 'zsw';
      g.dataset.id = z.id;
      for (const [role] of z.colors) {
        const b = document.createElement('button');
        b.className = 'sw';
        b.dataset.id = z.id;
        b.dataset.role = role;
        b.addEventListener('pointerdown', onSwatchDown);
        b.addEventListener('pointerenter', onSwatchEnter);
        b.addEventListener('click', onSwatchClick);
        g.append(b);
      }
      layer.append(g);
    }
  }
  const k = $('stage').clientWidth / MAP_W;  // screen pixels a map pixel
  const spot = Math.round(Math.max(12, Math.min(22, 8.4 * k)));  // a cell's button, smaller in a small window
  for (const g of layer.children) {
    const z = pal.find((p) => p.id === g.dataset.id);
    const label = (b) => {
      const hex = colorOf(z.id, b.dataset.role);
      b.style.setProperty('--v', hex);
      b.title = `${z.name} · ${b.dataset.role}: ${hex}`;
      b.setAttribute('aria-label', b.title);
    };
    if (z.cells) {  // a colour a cell: each button in its cell's lower right corner, inside the cell
      g.classList.add('cells');
      g.style.width = '';
      for (const b of g.children) {
        const [x, y, w, h] = z.cells[b.dataset.role] || z.area || [0, 0, MAP_W, MAP_H];
        b.style.left = ((x + w) / MAP_W * 100) + '%';
        b.style.top = ((y + h) / MAP_H * 100) + '%';
        const size = Math.max(10, Math.min(spot, Math.floor(Math.min(w, h) * k) - 6));
        b.style.width = b.style.height = size + 'px';
        label(b);
      }
      continue;
    }
    const [x, y, w, h] = z.area || [0, 0, MAP_W, MAP_H];
    g.style.left = ((x + w) / MAP_W * 100) + '%';
    g.style.top = ((y + h) / MAP_H * 100) + '%';
    // Buttons 22 px with 3 px between, 3 px padding and a 1 px border; 3 px clear of the zone's left side.
    const n = g.children.length, fit = Math.max(1, Math.floor((w * k - 3 - 8 - 3 + 3) / 25));
    const rows = Math.ceil(n / fit), cols = Math.ceil(n / rows);
    g.style.width = (cols * 25 - 3 + 8) + 'px';
    g.classList.toggle('col', rows > 1);
    for (const b of g.children) label(b);
  }
}

// Speed: a power of two from ¼× to 4×, sticking to 1× near the middle.
$('speed').addEventListener('input', (e) => {
  sliding = true;
  let v = Number(e.target.value);
  if (Math.abs(v) < 0.06) v = 0;
  state.speed = Math.round(Math.pow(2, v) * 100) / 100;
  renderMapPanel();
  layoutChanged();
});
$('speed').addEventListener('change', () => { sliding = false; commit(); renderMapPanel(); });
$('speed').addEventListener('dblclick', () => { sliding = false; state.speed = 1; renderMapPanel(); commit(); });

// Overall brightness of all LEDs, for every preset: kept by the host in its settings, not in the preset.
let brightness = 100;
function renderBright() {
  $('bright').value = String(brightness);
  $('brightVal').textContent = brightness + '%';
}
$('bright').addEventListener('input', (e) => { brightness = Number(e.target.value); renderBright(); send('brightness', { value: brightness }); });
$('bright').addEventListener('change', () => send('brightness', { value: brightness, save: true }));
$('bright').addEventListener('dblclick', () => { brightness = 100; renderBright(); send('brightness', { value: 100, save: true }); });

$('resetMapBtn').addEventListener('click', () => {
  closePicker();
  state.speed = 1;
  state.colors = {};
  renderMapPanel();
  commit();
});

// ---------- colour picker ----------

// Saturation and brightness, hue, and the value as RGB, HSL or hex. Colours apply while they are chosen;
// closing keeps the last one, Esc puts back the colour it had.
const picker = { anchor: null, on: null, live: false, last: '', h: 0, s: 0, v: 0, mode: 'rgb' };
try { const m = localStorage.getItem('rgboris.pickMode'); if (['rgb', 'hsl', 'hex'].includes(m)) picker.mode = m; } catch (err) { /* default */ }

const clamp = (v, lo, hi) => Math.max(lo, Math.min(hi, v));
function hsvToRgb(h, s, v) {
  const f = (n) => { const k = (n + h / 60) % 6; return v - v * s * Math.max(0, Math.min(k, 4 - k, 1)); };
  return [f(5), f(3), f(1)].map((x) => Math.round(x * 255));
}
function hueOf(r, g, b, max, d) {
  if (!d) return 0;
  const h = max === r ? ((g - b) / d) % 6 : max === g ? (b - r) / d + 2 : (r - g) / d + 4;
  return (h * 60 + 360) % 360;
}
function rgbToHsv([r, g, b]) {
  r /= 255; g /= 255; b /= 255;
  const max = Math.max(r, g, b), d = max - Math.min(r, g, b);
  return { h: hueOf(r, g, b, max, d), s: max ? d / max : 0, v: max };
}
function rgbToHsl([r, g, b]) {
  r /= 255; g /= 255; b /= 255;
  const max = Math.max(r, g, b), min = Math.min(r, g, b), d = max - min, l = (max + min) / 2;
  return [Math.round(hueOf(r, g, b, max, d)) % 360, Math.round(d ? d / (1 - Math.abs(2 * l - 1)) * 100 : 0), Math.round(l * 100)];
}
function hslToRgb(h, s, l) {
  s /= 100; l /= 100;
  const a = s * Math.min(l, 1 - l);
  const f = (n) => { const k = (n + h / 30) % 12; return l - a * Math.max(-1, Math.min(k - 3, 9 - k, 1)); };
  return [f(0), f(8), f(4)].map((x) => Math.round(x * 255));
}
const hexOfRgb = (c) => '#' + c.map((x) => clamp(x, 0, 255).toString(16).padStart(2, '0')).join('');
const rgbOfHex = (h) => [1, 3, 5].map((i) => parseInt(h.substr(i, 2), 16));
const pickerHex = () => hexOfRgb(hsvToRgb(picker.h, picker.s, picker.v));

function parseHex(text) {
  let t = text.trim().toLowerCase();
  if (!t.startsWith('#')) t = '#' + t;
  if (/^#[0-9a-f]{3}$/.test(t)) t = '#' + t[1] + t[1] + t[2] + t[2] + t[3] + t[3];
  return HEX.test(t) ? t : null;
}

// A grey keeps the hue the picker had.
function setPickerRgb(rgb) {
  const { h, s, v } = rgbToHsv(rgb);
  if (s > 0 && v > 0) picker.h = h;
  picker.s = s;
  picker.v = v;
}

const SV_EDGE = 7;  // half the ring
const FIELDS = { rgb: ['R', 'G', 'B'], hsl: ['H', 'S', 'L'], hex: ['HEX'] };
const fieldInputs = () => [...$('pickInputs').querySelectorAll('input')];

function buildFields() {
  const box = $('pickInputs');
  box.innerHTML = '';
  for (const name of FIELDS[picker.mode]) {
    const l = document.createElement('label');
    const i = document.createElement('input');
    i.type = 'text';
    i.spellcheck = false;
    i.maxLength = picker.mode === 'hex' ? 7 : 3;
    i.setAttribute('aria-label', name);
    i.addEventListener('input', onFieldInput);
    i.addEventListener('keydown', onFieldKey);
    i.addEventListener('blur', () => { if (picker.on) renderPicker(); });
    l.append(i, document.createTextNode(name));
    box.append(l);
  }
}

function renderPicker() {
  const hex = pickerHex(), p = $('picker'), rgb = rgbOfHex(hex);
  p.style.setProperty('--h', String(Math.round(picker.h)));
  p.style.setProperty('--v', hex);
  const dot = p.querySelector('.pick-dot');
  dot.style.left = `calc(${SV_EDGE}px + ${picker.s} * (100% - ${2 * SV_EDGE}px))`;  // the ring stays whole at the edges
  dot.style.top = `calc(${SV_EDGE}px + ${1 - picker.v} * (100% - ${2 * SV_EDGE}px))`;
  $('pickHue').value = String(Math.round(picker.h) % 360);
  let vals = [hex];
  if (picker.mode === 'rgb') vals = rgb;
  if (picker.mode === 'hsl') { vals = rgbToHsl(rgb); if (!vals[1]) vals[0] = Math.round(picker.h) % 360; }
  fieldInputs().forEach((i, k) => { if (i !== document.activeElement) i.value = String(vals[k]); });
}

// The colour shown is applied (once per change).
function emit() {
  renderPicker();
  const hex = pickerHex();
  if (!picker.on || hex === picker.last) return;
  picker.last = hex;
  picker.live = true;
  picker.on.live(hex);
}

function onFieldInput() {
  const vals = fieldInputs().map((i) => i.value.trim());
  if (picker.mode === 'hex') {
    const h = parseHex(vals[0]);
    if (h) { setPickerRgb(rgbOfHex(h)); emit(); }
    return;
  }
  const n = vals.map((v) => (/^\d{1,3}$/.test(v) ? Number(v) : NaN));
  if (n.some((x) => isNaN(x))) return;
  if (picker.mode === 'rgb' && n.every((x) => x <= 255)) setPickerRgb(n);
  else if (picker.mode === 'hsl' && n[0] < 360 && n[1] <= 100 && n[2] <= 100) { setPickerRgb(hslToRgb(...n)); picker.h = n[0]; } else return;
  emit();
}

function onFieldKey(e) {
  if (e.key === 'Enter') { e.preventDefault(); closePicker(true); return; }
  if ((e.key !== 'ArrowUp' && e.key !== 'ArrowDown') || picker.mode === 'hex') return;
  e.preventDefault();
  const k = fieldInputs().indexOf(e.target), max = picker.mode === 'rgb' ? 255 : k ? 100 : 359;
  const step = (e.key === 'ArrowUp' ? 1 : -1) * (e.shiftKey ? 10 : 1);
  e.target.value = String(clamp((Number(e.target.value) || 0) + step, 0, max));
  onFieldInput();
}

const sv = $('pickSv');
function svAt(e) {
  const r = sv.getBoundingClientRect();
  picker.s = clamp((e.clientX - r.left - SV_EDGE) / (r.width - 2 * SV_EDGE), 0, 1);
  picker.v = 1 - clamp((e.clientY - r.top - SV_EDGE) / (r.height - 2 * SV_EDGE), 0, 1);
  emit();
}
sv.addEventListener('pointerdown', (e) => {
  if (e.button !== 0) return;
  e.preventDefault();
  sv.setPointerCapture(e.pointerId);
  sv.focus({ preventScroll: true });
  svAt(e);
});
sv.addEventListener('pointermove', (e) => { if (sv.hasPointerCapture(e.pointerId)) svAt(e); });
sv.addEventListener('keydown', (e) => {
  if (e.key === 'Enter') { e.preventDefault(); closePicker(true); return; }
  const st = e.shiftKey ? 0.1 : 0.01;
  const d = { ArrowLeft: [-st, 0], ArrowRight: [st, 0], ArrowUp: [0, st], ArrowDown: [0, -st] }[e.key];
  if (!d) return;
  e.preventDefault();
  picker.s = clamp(picker.s + d[0], 0, 1);
  picker.v = clamp(picker.v + d[1], 0, 1);
  emit();
});
$('pickHue').addEventListener('input', (e) => { picker.h = Number(e.target.value); emit(); });
$('pickHue').addEventListener('keydown', (e) => { if (e.key === 'Enter') { e.preventDefault(); closePicker(true); } });

$('pickMode').addEventListener('click', () => {
  picker.mode = { rgb: 'hsl', hsl: 'hex', hex: 'rgb' }[picker.mode];
  try { localStorage.setItem('rgboris.pickMode', picker.mode); } catch (err) { /* not kept */ }
  buildFields();
  renderPicker();
});

// A colour from anywhere on the screen, where the browser offers it.
if (!('EyeDropper' in window)) $('pickEye').classList.add('hidden');
$('pickEye').addEventListener('click', async () => {
  const on = picker.on;
  try {
    const res = await new window.EyeDropper().open();
    const hex = parseHex(res.sRGBHex || '');
    if (hex && picker.on === on) { setPickerRgb(rgbOfHex(hex)); emit(); }
  } catch (err) { /* cancelled */ }
});

// Opens by `anchor`; on = {live(hex), accept(), cancel()}.
function openPicker(anchor, value, on) {
  closePicker();
  Object.assign(picker, { anchor, on, live: false, last: value });
  anchor.classList.add('picking');
  setPickerRgb(rgbOfHex(value));
  renderPicker();
  const p = $('picker');
  p.classList.remove('hidden');
  // Under the button, else above it, else beside it; always inside the window.
  const r = anchor.getBoundingClientRect(), pw = p.offsetWidth, ph = p.offsetHeight, m = 8;
  let x = r.left + r.width / 2 - pw / 2, y = r.bottom + m;
  if (y + ph > innerHeight - m) {
    y = r.top - m - ph;
    if (y < m) {
      y = r.top + r.height / 2 - ph / 2;
      x = r.left - m - pw >= m ? r.left - m - pw : r.right + m;
    }
  }
  p.style.left = clamp(x, m, innerWidth - pw - m) + 'px';
  p.style.top = clamp(y, m, innerHeight - ph - m) + 'px';
}

// Closing keeps the colour; `cancel` (Esc) puts back the one it had. `back`: focus returns to its button.
function closePicker(back = false, cancel = false) {
  if (!picker.on) return;
  const { anchor, on, live } = picker;
  picker.on = null;
  picker.anchor = null;
  $('picker').classList.add('hidden');
  anchor.classList.remove('picking');
  if (cancel) { if (live) on.cancel(); } else on.accept();
  if (back && anchor.isConnected) anchor.focus();
}

// A click outside closes it (on its own button the button closes it).
document.addEventListener('pointerdown', (e) => {
  if (picker.on && !$('picker').contains(e.target) && !picker.anchor.contains(e.target)) closePicker();
}, true);
addEventListener('resize', () => closePicker());
buildFields();

// ---------- brush ----------

// One button: a click takes or puts away the brush, a right click chooses its colour. With the brush on,
// a click on a colour (or a stroke across several) paints them in the brush colour.
const brush = { on: false, color: '#ff0000' };
let painting = false;
try { const c = localStorage.getItem('rgboris.brush'); if (HEX.test(c || '')) brush.color = c; } catch (err) { /* default */ }

function setBrush(on) {
  brush.on = on;
  document.body.classList.toggle('brushing', on);
  $('brushBtn').classList.toggle('on', on);
  $('brushBtn').setAttribute('aria-pressed', on ? 'true' : 'false');
}

function renderBrush() {
  $('brushBtn').querySelector('.well').style.setProperty('--v', brush.color);
}

$('brushBtn').addEventListener('click', () => {
  if (picker.anchor === $('brushBtn')) { closePicker(); return; }  // its colour chosen: the brush is taken
  closePicker();
  setBrush(!brush.on);
});
$('brushBtn').addEventListener('contextmenu', (e) => {
  e.preventDefault();
  const b = $('brushBtn');
  if (picker.anchor === b) { closePicker(); return; }
  const orig = brush.color;
  openPicker(b, orig, {
    live: (hex) => { brush.color = hex; renderBrush(); },
    accept: () => {
      try { localStorage.setItem('rgboris.brush', brush.color); } catch (err) { /* not kept */ }
      setBrush(true);
    },
    cancel: () => { brush.color = orig; renderBrush(); },
  });
});

function onSwatchDown(e) {
  if (!brush.on || e.button !== 0) return;
  e.preventDefault();
  painting = true;
  setColor(e.currentTarget.dataset.id, e.currentTarget.dataset.role, brush.color, false);
}

function onSwatchEnter(e) {
  if (painting && (e.buttons & 1)) setColor(e.currentTarget.dataset.id, e.currentTarget.dataset.role, brush.color, false);
}

addEventListener('pointerup', () => { if (painting) { painting = false; commit(); } });
addEventListener('pointercancel', () => { if (painting) { painting = false; commit(); } });

function onSwatchClick(e) {
  if (brush.on) return;  // painted on pointerdown
  const b = e.currentTarget;
  if (picker.anchor === b) { closePicker(); return; }
  const { id, role } = b.dataset, orig = colorOf(id, role);
  openPicker(b, orig, {
    live: (hex) => setColor(id, role, hex, false),
    accept: () => commit(),
    cancel: () => { setColor(id, role, orig, false); syncDirty(); },
  });
}

renderBrush();
try { const t = localStorage.getItem('rgboris.tab'); if (TABS.includes(t)) wantTab = t; } catch (err) { /* Zones */ }
applyTab();

const relayout = new ResizeObserver(layoutStage);
for (const id of ['content', 'devicesPane', 'mapPane']) relayout.observe($(id));
document.addEventListener('dragover', (e) => e.preventDefault());
document.addEventListener('drop', (e) => e.preventDefault());
document.addEventListener('selectstart', (e) => { if (e.target.tagName !== 'INPUT') e.preventDefault(); });

if (host) {
  host.addEventListener('message', (e) => onMessage(e.data));
  send('init');
} else {
  // Opened outside RGBoris (plain browser): a static demo so the layout can be checked.
  onMessage({
    type: 'init', mapW: 320, mapH: 200, status: { strip: { ok: true, msg: '' }, card: { ok: false, msg: 'no answer' } },
    modules: [
      { id: 'strip', name: 'LED strip', leds: Array.from({ length: 20 }, (_, i) => [(i + .5) / 20, .5, '']), def: { x: 20, y: 14, w: 280, h: 10, rot: 0 } },
      { id: 'card', name: 'Graphics card', leds: [[.3, .83], [.5, .83], [.7, .83], [.7, .5]], def: { x: 130, y: 118, w: 110, h: 44, rot: 0 } },
    ],
    preset: { name: 'Demo', map: '', mapName: '', presets: ['Aurora', 'Demo', 'A very long preset name to check truncation'], presetMaps: { Aurora: '04-aurora.html' }, modules: {}, dirty: false },
  });
}
layoutStage();
