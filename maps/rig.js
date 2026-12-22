// RGBoris rig: the engine behind the show maps, a fixed layout of six zones on the 320×200 map. Place your devices'
// frames on the zones the way you like; every LED takes the colour under it.
//
// For each frame, a show gives every cell of the layout a colour. The engine paints the zones so that the colour at
// each cell is exactly that colour, with smooth blending in between. The zones and their cells:
//   top      Top band, 18 cells in a row, cell 1 on the left.
//   bottom   Bottom band, two halves of 6 cells. The right half repeats the left one (a show sets cells 1–6), except
//            in a show with one colour per cell, where all 12 cells are independent.
//   left     Left column, 12 cells, cell 1 at the bottom.
//   right    Right column, 12 cells, cell 1 at the bottom.
//   upper    Upper middle: three cells in a row and a fourth above the right one.
//   lower    Lower middle: three cells in a row, cell 1 on the right.
//
// A map:  <script src="rig.js"></script><script src="rig-shows.js"></script><script>RIG.run('vortex')</script>
// A show: RIG.show(name, (t, L) => { L.top[i] = [r, g, b]; ... }), with t in seconds and colours 0–255. Every cell
// is black at the start of each frame. RIG.reel(names, seconds, fade) plays several shows in turn.
// A show may draw the map itself: RIG.show(name, fn, (ctx, L, t, K) => { ... }) paints the whole 320×200 map and
// finishes with RIG.pads(ctx, L), which puts each cell's colour on that cell's point. RIG.cells paints a sharp
// square for each cell.
//
// Settings from RGBoris (its Map tab): the speed, and the colours of a show that names them. A show with a
// palette, RIG.show(name, fn, painter, { top: { Left: [255, 0, 0], ... }, bottom: { ... }, ... }) (the bundled
// shows use up to 5 colours per zone), receives the colours for each frame as fn(t, L, K): K.top.Left is the colour
// that the user chose for that zone, or the show's own colour. Only a show that runs alone (RIG.run) takes the
// user's colours; in a reel every show keeps its own.
'use strict';

const RIG = (() => {
  const W = 320, H = 200, C1 = W / 3, C2 = W * 2 / 3, TAU = Math.PI * 2;
  const COUNT = { top: 18, bottom: 12, left: 12, right: 12, upper: 4, lower: 3 };
  const range = (n, f) => Array.from({ length: n }, (_, i) => f(i));

  // Where each cell is read (map units).
  const ROW_Y = 46 + 44 * 2.5 / 3;
  const AT = {
    top: range(18, (i) => [10 + (i + 0.5) * 300 / 18, 18]),
    bottom: range(12, (i) => [10 + (i + 0.5) * 25, 182]),
    left: range(12, (i) => [53.3, 45 + (11.5 - i) * 110 / 12]),
    right: range(12, (i) => [266.7, 45 + (11.5 - i) * 110 / 12]),
    upper: [[140, ROW_Y], [160, ROW_Y], [180, ROW_Y], [180, 68]],
    lower: [[190, 132], [160, 132], [130, 132]],  // cell 1 on the right
  };

  // Where each cell sits in an imagined scene behind the map, for waves that cross it: x from the left (0) to the
  // right (1), y from the top (0) to the bottom (1). The top band and each bottom half are rings in it; `edge` is the
  // bottom's cells 1–6 once more, as a column at the right side. The lower middle stays out of the scene.
  const POS = {
    top: range(18, (i) => [0.3 + 0.07 * Math.cos(TAU * i / 18), 0.12 + 0.07 * Math.sin(TAU * i / 18)]),
    bottom: range(12, (i) => [0.47 + 0.04 * Math.cos(TAU * i / 12), 0.37 + 0.04 * Math.sin(TAU * i / 12)]),
    edge: range(6, (i) => [0.95, 0.5 + 0.12 * Math.sin(TAU * i / 6)]),  // = bottom cells 1–6
    left: range(12, (i) => [0.6, 0.5 - i * 0.025]),
    right: range(12, (i) => [0.63, 0.5 - i * 0.025]),
    upper: [[0.25, 0.66], [0.42, 0.66], [0.59, 0.66], [0.72, 0.62]],
  };

  const clamp01 = (v) => (v < 0 ? 0 : v > 1 ? 1 : v);
  const frac = (x) => x - Math.floor(x);
  const u = {
    TAU, clamp01, frac,
    mod: (a, n) => ((a % n) + n) % n,  // also for a < 0, unlike %
    mix: (a, b, k) => [a[0] + (b[0] - a[0]) * k, a[1] + (b[1] - a[1]) * k, a[2] + (b[2] - a[2]) * k],
    scale: (c, k) => [c[0] * k, c[1] * k, c[2] * k],
    add: (a, b) => [a[0] + b[0], a[1] + b[1], a[2] + b[2]],
    max: (a, b) => [Math.max(a[0], b[0]), Math.max(a[1], b[1]), Math.max(a[2], b[2])],
    // Hue in turns (0–1), saturation and value 0–1.
    hsv(h, s = 1, v = 1) {
      h = frac(h) * 6;
      const i = Math.floor(h) % 6, f = h - Math.floor(h);
      const p = v * (1 - s), q = v * (1 - s * f), r = v * (1 - s * (1 - f));
      const c = [[v, r, p], [q, v, p], [p, v, r], [p, q, v], [r, p, v], [v, p, q]][i];
      return [c[0] * 255, c[1] * 255, c[2] * 255];
    },
    hash: (n) => frac(Math.sin(n * 127.1 + 311.7) * 43758.5453),
    // Smooth random 0–1, about one change per unit of x.
    noise(x) {
      const i = Math.floor(x), f = x - i, s = f * f * (3 - 2 * f);
      return u.hash(i) + (u.hash(i + 1) - u.hash(i)) * s;
    },
    // 0 before dt = 0, rises for `attack` seconds, then fades with time constant `decay`.
    pulse: (dt, attack, decay) => (dt < 0 ? 0 : dt < attack ? dt / attack : Math.exp(-(dt - attack) / decay)),
    // A comet on a ring: head at `head` (turns) moving in direction `dir` (+1 or -1), tail about `tail` turns.
    comet: (x, head, tail, dir = 1) => Math.exp(-frac((head - x) * dir) / tail),
    dist: (a, b) => Math.hypot(a[0] - b[0], a[1] - b[1]),
    // Events about every `gap` seconds, each at a random moment of its slot and lasting `life` seconds, a slot
    // having one by `chance`. Calls f(age, id) for every event under way at t (id: a number to draw randoms from).
    events(t, gap, life, seed, f, chance = 1) {
      const now = Math.floor(t / gap);
      for (let k = now - Math.ceil(life / gap) - 1; k <= now; k++) {
        const id = k * 7.13 + seed;
        if (chance < 1 && u.hash(id + 0.37) >= chance) continue;
        const age = t - (k + u.hash(id)) * gap;
        if (age >= 0 && age < life) f(age, id);
      }
    },
  };

  // ---------- painting ----------

  let ctx = null;
  const css = (c, a = 1) => `rgba(${c[0]},${c[1]},${c[2]},${a})`;

  // Colours of `pts` (cell points) spread along x (or y) over a rectangle. Each colour holds for a unit either
  // side of its point.
  function ramp(x0, y0, x1, y1, pts, cols, alongX) {
    const a = alongX ? x0 : y0, len = alongX ? x1 - x0 : y1 - y0;
    const g = alongX ? ctx.createLinearGradient(x0, 0, x1, 0) : ctx.createLinearGradient(0, y0, 0, y1);
    pts.map((p, i) => [(alongX ? p[0] : p[1]) - a, i]).sort((p, q) => p[0] - q[0]).forEach(([d, i]) => {
      g.addColorStop(Math.max(0, d - 1) / len, css(cols[i]));
      g.addColorStop(Math.min(len, d + 1) / len, css(cols[i]));
    });
    ctx.fillStyle = g;
    ctx.fillRect(x0, y0, x1 - x0, y1 - y0);
  }

  // The default painting: every zone filled from its cells' colours, the bottom band in its two halves; the zones
  // meet edge to edge, at full colour up to their borders.
  function zones(c, L) {
    const X1 = Math.round(C1), X2 = Math.round(C2);  // column borders on whole pixels: no darker seam where zones meet
    ctx = c;
    ctx.fillStyle = '#000';
    ctx.fillRect(0, 0, W, H);
    ramp(0, 0, W, 36, AT.top, L.top, true);
    ramp(0, 164, W / 2, H, AT.bottom.slice(0, 6), L.bottom.slice(0, 6), true);
    ramp(W / 2, 164, W, H, AT.bottom.slice(6), L.bottom.slice(6), true);
    ramp(0, 36, X1, 164, AT.left, L.left, false);
    ramp(X2, 36, W, 164, AT.right, L.right, false);
    ramp(X1, 36, X2, 100, AT.upper.slice(0, 3), L.upper, true);
    const [lx, ly] = AT.upper[3], lc = L.upper[3];
    const g = ctx.createRadialGradient(lx, ly, 0, lx, ly, 12);
    g.addColorStop(0, css(lc));
    g.addColorStop(0.3, css(lc));
    g.addColorStop(1, css(lc, 0));
    ctx.fillStyle = g;
    ctx.fillRect(lx - 12, ly - 12, 24, 24);
    ramp(X1, 100, X2, 164, AT.lower, L.lower, true);
  }

  // Pixel painting: a sharp square of flat colour round each cell's point, black between them, no blending; for
  // shows that switch colours in steps. Squares as [x, y, w, h].
  const CELLS = (() => {
    const r = (x0, y0, x1, y1) => [x0, y0, x1 - x0, y1 - y0];
    const row = (i) => [45 + (11 - i) * 110 / 12 + 0.8, 45 + (12 - i) * 110 / 12 - 0.8];  // cell 1 at the bottom
    return {
      top: range(18, (i) => r(10 + i * 300 / 18 + 1, 6, 10 + (i + 1) * 300 / 18 - 1, 30)),
      bottom: range(12, (i) => r(10 + i * 25 + 1, 170, 10 + (i + 1) * 25 - 1, 194)),
      left: range(12, (i) => r(8, row(i)[0], 98.6, row(i)[1])),
      right: range(12, (i) => r(221.4, row(i)[0], 312, row(i)[1])),
      upper: [r(131, 76, 149, 96), r(151, 76, 169, 96), r(171, 76, 189, 96), r(171, 50, 189, 72)],
      lower: [r(177, 108, 203, 156), r(147, 108, 173, 156), r(117, 108, 143, 156)],
    };
  })();
  function cells(c, L) {
    c.fillStyle = '#000';
    c.fillRect(0, 0, W, H);
    for (const k in CELLS) {
      CELLS[k].forEach((rc, i) => {
        c.fillStyle = css(L[k][i]);
        c.fillRect(rc[0], rc[1], rc[2], rc[3]);
      });
    }
  }

  // A disc of each cell's colour on its point, for shows that paint the map themselves.
  function pads(c, L, r = 2.2) {
    for (const k in AT) {
      AT[k].forEach(([x, y], i) => {
        c.fillStyle = css(L[k][i]);
        c.beginPath();
        c.arc(x, y, r, 0, TAU);
        c.fill();
      });
    }
  }

  // ---------- running ----------

  const shows = {}, painters = {}, palettes = {}, perCell = new Set();  // perCell: shows with a colour a cell
  const byte = (v) => (v > 255 ? 255 : v >= 0 ? Math.round(v) : 0);  // NaN -> 0

  // ---------- settings from RGBoris ----------

  // The zones as RGBoris shows them on its Map tab: a name and the place on the map [x, y, w, h].
  const ZONES = {
    top: ['Top', [0, 0, W, 36]], bottom: ['Bottom', [0, 164, W, 36]], left: ['Left', [0, 36, C1, 128]],
    right: ['Right', [C2, 36, W - C2, 128]], upper: ['Upper middle', [C1, 36, C2 - C1, 64]],
    lower: ['Lower middle', [C1, 100, C2 - C1, 64]],
  };
  const HEX = /^#[0-9a-f]{6}$/i;
  const rgbOf = (h) => { const n = parseInt(h.slice(1), 16); return [(n >> 16) & 255, (n >> 8) & 255, n & 255]; };
  const hexOf = (c) => '#' + c.map((v) => byte(v).toString(16).padStart(2, '0')).join('');
  let active = null;  // the show run alone: the only one that takes the user's colours

  // The colours of a show's palette for this frame: {zone: {role: [r, g, b]}}.
  function colorsFor(name) {
    const pal = palettes[name], K = {};
    if (!pal) return K;
    for (const z in pal) {
      const own = (name === active && api.colors && api.colors[z]) || {};
      K[z] = {};
      for (const role in pal[z]) K[z][role] = HEX.test(own[role] || '') ? rgbOf(own[role]) : pal[z][role];
    }
    return K;
  }

  // Tells RGBoris what can be set (MAP_FORMAT.md): the speed, and each zone of the palette with its name, place and
  // colours; takes its settings: {type: 'params', speed, colors: {zone: {role: '#rrggbb'}}}.
  function hello(name, opts = {}) {
    const webview = window.chrome && window.chrome.webview;
    if (!webview) return;
    webview.addEventListener('message', (e) => {
      const m = e.data || {};
      if (m.type !== 'params') return;
      const s = Number(m.speed);
      api.speed = s >= 0.25 && s <= 4 ? s : 1;
      api.colors = m.colors && typeof m.colors === 'object' ? m.colors : {};
    });
    const zones = [];
    for (const z in (name && palettes[name]) || {}) {
      const pal = palettes[name][z];
      const zone = { id: z, name: ZONES[z][0], area: ZONES[z][1], colors: Object.entries(pal).map(([r, c]) => [r, hexOf(c)]) };
      // A show with a colour a cell (roles "LED 1"...) tells where each cell is: its button sits on the cell.
      if (opts.perLed) {
        zone.cells = {};
        CELLS[z].forEach((r, i) => { if (('LED ' + (i + 1)) in pal) zone.cells['LED ' + (i + 1)] = r; });
      }
      zones.push(zone);
    }
    webview.postMessage({ type: 'map', animated: opts.animated !== false, zones });
  }

  function frameOf(name, t) {
    const L = {};
    for (const k in COUNT) L[k] = range(COUNT[k], () => [0, 0, 0]);
    shows[name](t, L, colorsFor(name));
    if (!perCell.has(name)) for (let j = 6; j < 12; j++) L.bottom[j] = L.bottom[j - 6];  // right half repeats the left
    for (const k in L) L[k] = L[k].map((c) => c.map(byte));
    return L;
  }

  // `frame(t)` gives the shows of the moment: [{name, L, weight}], the first at full weight, a second one fading in
  // over it.
  function start(frame) {
    const canvas = document.querySelector('canvas') || document.body.appendChild(document.createElement('canvas'));
    const main = canvas.getContext('2d', { alpha: false });
    const over = document.createElement('canvas'), overCtx = over.getContext('2d', { alpha: false });
    const fit = () => {
      const d = window.devicePixelRatio || 1;
      over.width = canvas.width = Math.max(1, Math.round(innerWidth * d));
      over.height = canvas.height = Math.max(1, Math.round(innerHeight * d));
    };
    addEventListener('resize', fit);
    fit();
    const draw = (c, s, t) => {
      c.setTransform(canvas.width / W, 0, 0, canvas.height / H, 0, 0);
      (painters[s.name] || zones)(c, s.L, t, colorsFor(s.name));
    };
    // Time starts at the first frame (a frame's timestamp can be earlier than the moment the script ran) and runs
    // at the speed RGBoris sets, without a jump when the speed changes.
    let prev = null, clock = 0;
    const tick = (now) => {
      requestAnimationFrame(tick);
      if (prev === null) prev = now;
      clock += (Math.max(0, now - prev) / 1000) * api.speed;
      prev = now;
      const t = api.freeze != null ? api.freeze : clock;
      try {  // a frame that fails is skipped; the show goes on
        const [a, b] = frame(t);
        draw(main, a, t);
        let L = a.L;
        if (b) {  // the next show fades in: painted apart, laid over with its weight
          draw(overCtx, b, t);
          main.setTransform(1, 0, 0, 1, 0, 0);
          main.globalAlpha = b.weight;
          main.drawImage(over, 0, 0);
          main.globalAlpha = 1;
          L = {};
          for (const k in a.L) L[k] = a.L[k].map((c, i) => u.mix(c, b.L[k][i], b.weight).map(byte));
        }
        api.last = L;
      } catch (e) {
        api.error = String((e && e.stack) || e);
      }
    };
    requestAnimationFrame(tick);
  }

  // The zone of the map a point is in (the default painting's zones).
  const zoneAt = (x, y) => (y < 36 ? 'top' : y >= 164 ? 'bottom' : x < C1 ? 'left' : x >= C2 ? 'right' : y < 100 ? 'upper' : 'lower');

  const api = {
    COUNT, AT, POS, u, zoneAt, palettes,
    freeze: null,  // a time in seconds holds the show still (for tests)
    last: null,    // the colours of the last frame
    error: null,   // the last error of a frame
    speed: 1,      // set by RGBoris, 0.25–4
    colors: {},    // set by RGBoris: {zone: {role: '#rrggbb'}}
    show(name, fn, painter, palette) {
      shows[name] = fn;
      if (painter) painters[name] = painter;
      if (palette) palettes[name] = palette;
    },
    pads,
    cells,
    frame: frameOf,  // the colours of a show at time t, without painting (for tests)
    // opts: {animated: false} for a still show (no speed), {perLed: true} for one colour a cell.
    run(name, opts = {}) {
      active = name;
      if (opts.perLed) perCell.add(name);
      hello(name, opts);
      start((t) => [{ name, L: frameOf(name, t), weight: 1 }]);
    },
    // Several shows in turn, `seconds` each, crossfading over the last `fade` seconds.
    reel(names, seconds = 40, fade = 3) {
      active = null;
      hello(null);
      start((t) => {
        const n = names.length, k = u.mod(Math.floor(t / seconds), n), into = u.mod(t, seconds);
        const out = [{ name: names[k], L: frameOf(names[k], t), weight: 1 }];
        if (into > seconds - fade) {
          const next = names[(k + 1) % n];
          out.push({ name: next, L: frameOf(next, t), weight: (into - (seconds - fade)) / fade });
        }
        return out;
      });
    },
  };
  return api;
})();
