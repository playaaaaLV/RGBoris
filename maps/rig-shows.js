// The shows for rig.js (see there what each zone and cell is). Every show is a function of time only: the same t always
// gives the same colours, so shows can be mixed in a reel. A show with a few colours names them in a palette for
// each zone (the last argument of RIG.show), so they can be changed in RGBoris's Map tab; it reads them from K.
'use strict';

(() => {
  const { TAU, clamp01, frac, mod, mix, scale, add, max, hsv, hash, noise, pulse, comet, dist, events } = RIG.u;
  const P = RIG.POS;
  const WHITE = [255, 255, 255];
  const each = (n, f) => { for (let i = 0; i < n; i++) f(i); };
  // The same colours for every zone.
  const everywhere = (pal) => ({ top: pal, bottom: pal, left: pal, right: pal, upper: pal, lower: pal });

  // Heartbeat: the bottom band is the heart. Each beat (a strong "lub", a softer "dub") flashes it and runs through
  // the scene as a wave: up and down the side columns from the heart's height, along the upper middle, round the top
  // band, and last over the lower middle. The rate drifts between 60 and 100 bpm.
  RIG.show('heartbeat', (t, L, K) => {
    const cycle = 45;  // seconds for the rate to go up and back down
    const bpm = 80 + 20 * Math.sin(TAU * t / cycle);
    const beats = (80 / 60) * t - (20 / 60) * (cycle / TAU) * Math.cos(TAU * t / cycle);
    const len = 60 / bpm, since = frac(beats) * len;
    const beat = (delay) => {
      let v = 0;
      for (let back = 0; back < 3; back++) {  // a late cell may still glow from an earlier beat
        const dt = since + back * len - delay;
        v += pulse(dt, 0.03, 0.15) + 0.55 * pulse(dt - 0.25, 0.03, 0.2);
      }
      return v;
    };
    // Crimson at the heart, violet far from it; white-hot at the peak.
    const tone = (z, v, far) => {
      const base = mix(K[z].Heart, K[z].Far, far);
      return mix(mix(scale(base, 0.05), base, clamp01(v)), K[z].Peak, clamp01(v - 1) * 0.7);
    };
    const heart = [0.47, 0.37], speed = 1.4;  // scene widths a second
    const at = (z, p, extra = 0) => {
      const d = dist(p, heart);
      return tone(z, beat(d / speed + extra), clamp01(d * 1.6));
    };
    each(6, (j) => {  // the bottom's cells 1–6 (7–12 repeat them), also the scene's edge
      const glint = 0.12 * Math.pow(Math.max(0, Math.cos(TAU * (j / 6 - t * 0.2))), 6);  // between beats
      L.bottom[j] = max(add(tone('bottom', beat(j * 0.006), 0), scale(K.bottom.Heart, glint)), at('bottom', P.edge[j]));
    });
    each(18, (i) => { L.top[i] = at('top', P.top[i], 0.12 * i / 18); });
    each(12, (i) => { L.left[i] = at('left', P.left[i]); L.right[i] = at('right', P.right[i]); });
    each(4, (k) => { L.upper[k] = at('upper', P.upper[k]); });
    each(3, (k) => { L.lower[k] = tone('lower', 0.12 + 0.6 * beat(0.45 + k * 0.06), 0.35); });
  }, null, everywhere({ Heart: [255, 0, 45], Far: [170, 0, 255], Peak: [255, 190, 210] }));

  // Vortex: everything turns. Two comets chase round the top band; a comet spins the other way round each half of
  // the bottom band; two balls loop up one side column and down the other; the upper middle's cells run in turn and
  // the lower middle turns through the colour wheel. The speed swells, slows and now and then reverses.
  RIG.show('vortex', (t, L) => {
    const h = t * 0.03;
    const spin = 0.55 * t + 3 * Math.sin(TAU * t / 24);  // turns
    const speed = 0.55 + 3 * (TAU / 24) * Math.cos(TAU * t / 24);
    const dir = speed < 0 ? -1 : 1, tail = 0.03 + 0.12 * Math.min(1, Math.abs(speed));
    each(18, (i) => {
      const x = i / 18;
      L.top[i] = add(add(scale(hsv(h), comet(x, spin, tail, dir)), scale(hsv(h + 0.5), comet(x, spin + 0.5, tail, dir))),
        scale(hsv(h + 0.25), 0.06));
    });
    each(6, (j) => {
      L.bottom[j] = add(scale(hsv(h + 0.33), comet(j / 6, -1.3 * spin, tail * 1.8, -dir)), scale(hsv(h + 0.75), 0.07));
    });
    const loop = 0.7 * spin;
    const balls = (q) => add(add(scale(hsv(h + 0.15), comet(q, loop, tail * 0.6, dir)),
      scale(hsv(h + 0.65), comet(q, loop + 0.5, tail * 0.6, dir))), scale(hsv(h + 0.4), 0.05));
    each(12, (i) => {
      L.left[i] = balls((i / 11) * 0.5);       // up the left column...
      L.right[i] = balls(1 - (i / 11) * 0.5);   // ...and down the right one
    });
    const g = frac(spin * 1.5) * 3;
    each(3, (k) => {
      const d = Math.min(Math.abs(g - k), 3 - Math.abs(g - k));
      L.upper[k] = scale(hsv(h + 0.5), Math.pow(Math.max(0, 1 - d), 1.5));
    });
    L.upper[3] = scale(hsv(h), 0.6 + 0.4 * Math.sin(t * 2));
    each(3, (k) => { L.lower[k] = hsv(h + k / 3 + t * 0.02, 1, 0.9); });
  });

  // Inferno: the upper middle is the hearth, flames climb the side columns, the bottom band is a molten core
  // turning slowly, sparks whirl round the top band, the lower middle flickers with firelight, and every 20 seconds
  // the fire flares up from the bottom to the top.
  RIG.show('inferno', (t, L, K) => {
    // The fire's colours from cold to hot, each zone its own.
    const stops = (k) => [[0, [0, 0, 0]], [0.2, k.Embers], [0.45, k.Flame], [0.7, k.Blaze], [0.88, k.Glow], [1, k.Core]];
    const STOPS = {};
    for (const z in K) STOPS[z] = stops(K[z]);
    const fire = (z, v) => {
      const S = STOPS[z];
      v = clamp01(v);
      for (let s = 1; s < S.length; s++) {
        const [b, cb] = S[s];
        if (v <= b) { const [a, ca] = S[s - 1]; return mix(ca, cb, (v - a) / (b - a)); }
      }
      return S[S.length - 1][1];
    };
    const flare = (delay) => 0.55 * pulse(mod(t, 20) - 1 - delay, 0.25, 0.7);
    ['left', 'right'].forEach((z, s) => {
      const height = 0.75 + 0.35 * noise(t * 0.8 + s * 17);
      each(12, (i) => {
        const y = i / 11;
        const tongue = noise(i * 0.5 - t * 3 + s * 31) - 0.5;  // pockets of heat rising up the column
        L[z][i] = fire(z, clamp01(1 - y / height) * 0.85 + tongue * 0.55 * (1 - 0.4 * y) + flare(0.15 + y * 0.35));
      });
    });
    each(3, (k) => { L.upper[k] = fire('upper', 0.55 + 0.35 * noise(t * 3 + k * 7) + flare(0)); });
    L.upper[3] = fire('upper', 0.8 + 0.2 * noise(t * 5 + 40) + flare(0));
    each(6, (j) => {
      const hot = 0.45 + 0.3 * Math.cos(TAU * (j / 6 - t * 0.15)) + 0.25 * (noise(t * 2.5 + j * 3) - 0.5);
      L.bottom[j] = fire('bottom', hot + flare(0.45));
    });
    each(18, (i) => { L.top[i] = fire('top', 0.26 + 0.18 * noise(t * 1.3 + i * 0.8) + flare(0.8)); });
    // Sparks: about one every 0.7 s, flying round the top band for 0.8 s.
    for (let k = Math.floor(t / 0.7) - 1; k <= Math.floor(t / 0.7); k++) {
      const age = t - (k * 0.7 + hash(k * 3.1) * 0.7);
      if (age < 0 || age > 0.8) continue;
      const head = hash(k * 5.3) + age * 1.4, life = 1 - age / 0.8;
      each(18, (i) => { L.top[i] = add(L.top[i], scale(K.top.Glow, life * comet(i / 18, head, 0.08))); });
    }
    each(3, (k) => { L.lower[k] = fire('lower', 0.42 + 0.25 * noise(t * 4 + k * 3) + flare(1) * 0.5); });
  }, null, everywhere({ Embers: [80, 0, 0], Flame: [255, 25, 0], Blaze: [255, 110, 0], Glow: [255, 200, 30],
    Core: [255, 250, 190] }));

  // Club: a 128 bpm set in 16-bar phrases: 12 bars of groove, 4 bars of build-up with a strobe that speeds up,
  // then the drop flashes white and the next palette starts. The kick hits the bottom band, the snare flashes over
  // it and on the upper middle's fourth cell; the side columns are the left and right VU meters, hi-hats sparkle
  // round the top band, the upper middle's three cells step on eighths and the lower middle changes colour every bar.
  RIG.show('club', (t, L) => {
    const PALETTES = [[[255, 0, 170], [0, 220, 255]], [[255, 100, 0], [150, 0, 255]],
      [[40, 255, 0], [0, 80, 255]], [[255, 0, 40], [255, 180, 255]]];
    const b = t * 128 / 60, beat = Math.floor(b), f = b - beat;
    const bar = Math.floor(beat / 4), q = mod(beat, 4), pb = mod(bar, 16);
    const [A, B] = PALETTES[mod(Math.floor(bar / 16), PALETTES.length)];
    const kick = Math.exp(-f * 6);
    const snare = q === 1 || q === 3 ? Math.exp(-f * 7) : 0;
    const eighth = Math.floor(b * 2), hat = Math.exp(-frac(b * 2) * 9);
    const build = pb >= 12 ? ((pb - 12) * 4 + q + f) / 16 : 0;  // 0–1 over the last four bars
    const strobe = frac(b * [1, 1, 2, 4][Math.max(0, pb - 12)]) < 0.3;
    const drop = pb === 0 && q === 0 ? Math.exp(-f * 2.5) : 0;
    each(6, (j) => {
      L.bottom[j] = max(mix(scale(A, 0.08 + 0.92 * kick), WHITE, Math.pow(kick, 4) * 0.5), scale(B, 0.8 * snare));
    });
    [L.left, L.right].forEach((out, s) => {
      const lvl = Math.min(1, 0.45 + 0.65 * hash(beat * 3.3 + s * 1.7));
      const level = Math.max(lvl * (0.3 + 0.7 * Math.exp(-f * 2.5)), build);
      const peak = Math.max(level, lvl - 0.8 * f * f);
      each(12, (i) => { out[i] = (i + 0.5) / 12 <= level ? mix(A, B, i / 11) : scale(A, 0.04); });
      if (peak > 0.04) out[Math.min(11, Math.round(peak * 12 - 0.5))] = WHITE;
    });
    const seg = mod(beat * 3, 18);
    const sparks = [Math.floor(hash(eighth * 1.3) * 18), Math.floor(hash(eighth * 2.9) * 18)];
    each(18, (i) => {
      let c = add(scale(A, 0.05), mod(i - seg, 18) < 3 ? scale(B, 0.25 + 0.75 * kick) : [0, 0, 0]);
      if (sparks.includes(i)) c = add(c, scale(A, hat));
      L.top[i] = c;
    });
    each(3, (k) => { L.upper[k] = scale(A, mod(eighth, 3) === k ? 0.25 + 0.75 * hat : 0.04); });
    L.upper[3] = add(scale(WHITE, snare), scale(B, 0.15));
    each(3, (k) => { L.lower[k] = scale(mod(bar, 2) ? B : A, 0.45 + 0.35 * kick); });
    for (const key in L) {
      if (build > 0) L[key] = L[key].map((c) => (strobe ? mix(c, WHITE, 0.25 + 0.75 * build) : scale(c, 1 - 0.6 * build)));
      if (drop > 0) L[key] = L[key].map((c) => mix(c, WHITE, drop));
    }
  });

  // Matrix: columns of green symbols stream down a black map, each with a bright head. Every cell shows the stream
  // passing over it: the drops start on the top band, fall down the side columns (their streams run thicker), cross
  // the middle and end on the bottom band. The map shows the symbols.
  const MX = (() => {
    const CELL = 8, COLS = 40, ROWS = 25;
    const GLYPHS = 'ｦｱｲｳｴｵｶｷｸｹｺｻｼｽｾｿﾀﾁﾂﾃﾄﾅﾆﾇﾈﾉﾊﾋﾌﾍﾎﾏﾐﾑﾒﾓﾔﾕﾖﾗﾘﾙﾚﾛﾜﾝ0123456789Z:."=*+-<>|';
    // The drops of column c at time t: [head y, trail length] in map units.
    const drops = (c, t) => {
      const side = c === 6 || c === 33;  // the streams over the side columns
      const period = side ? 1.1 + 0.8 * hash(c + 0.5) : 1.4 + 1.4 * hash(c * 1.13 + 0.5);
      const out = [], now = Math.floor(t / period);
      for (let k = now - Math.ceil(13 / period); k <= now; k++) {
        const id = c * 97.3 + k * 13.7;
        const speed = 28 + 45 * hash(id + 2.3), len = 40 + 100 * hash(id + 3.7);
        const head = (t - (k + 0.7 * hash(id + 1.1)) * period) * speed - 4;
        if (head >= 0 && head - len <= 200) out.push([head, len]);
      }
      return out;
    };
    // Brightness (0–1) and how much of a head (0–1) at height y under the drops.
    const at = (ds, y) => {
      let v = 0, h = 0;
      for (const [head, len] of ds) {
        const d = head - y;
        if (d < 0 || d > len) continue;
        v = Math.max(v, Math.pow(1 - d / len, 1.6));
        h = Math.max(h, 1 - d / CELL);
      }
      return [v, h];
    };
    const colour = (v, h, k) => mix(scale(k.Code, v), k.Head, h);  // k: the zone's colours
    const css = (c) => `rgb(${c[0] | 0},${c[1] | 0},${c[2] | 0})`;
    return { CELL, COLS, ROWS, GLYPHS, drops, at, colour, css };
  })();
  RIG.show('matrix', (t, L, K) => {
    const cols = {};
    for (const k in RIG.AT) {
      RIG.AT[k].forEach(([x, y], i) => {
        const c = Math.floor(x / MX.CELL);
        const [v, h] = MX.at(cols[c] || (cols[c] = MX.drops(c, t)), y);
        L[k][i] = MX.colour(v, h, K[k]);
      });
    }
  }, (ctx, L, t, K) => {
    ctx.fillStyle = '#000';
    ctx.fillRect(0, 0, 320, 200);
    // The symbols are mirrored, as in the film: drawn with x turned round, at 320 - x.
    const m = ctx.getTransform();
    ctx.setTransform(-m.a, 0, 0, m.d, m.a * 320, 0);
    ctx.font = `${MX.CELL}px "MS Gothic", "Yu Gothic", monospace`;
    ctx.textAlign = 'center';
    ctx.textBaseline = 'middle';
    const heads = [];
    for (let c = 0; c < MX.COLS; c++) {
      const ds = MX.drops(c, t);
      if (!ds.length) continue;
      const x = 320 - (c + 0.5) * MX.CELL;
      for (let r = 0; r < MX.ROWS; r++) {
        const y = (r + 0.5) * MX.CELL, [v, h] = MX.at(ds, y);
        if (v < 0.04) continue;
        const k = K[RIG.zoneAt(320 - x, y)];  // the symbols take the colours of the zone they are in
        const rate = h > 0 ? 12 : 0.3 + 3 * hash(c * 3.7 + r * 1.9);  // symbols keep changing, the head fastest
        const g = MX.GLYPHS[Math.floor(hash(c * 31.7 + r * 7.3 + Math.floor(t * rate) * 0.61) * MX.GLYPHS.length)];
        if (h > 0.3) { heads.push([g, x, y, MX.colour(v, h, k), mix(k.Code, k.Head, 0.5)]); continue; }
        ctx.fillStyle = MX.css(MX.colour(v, Math.max(0, h), k));
        ctx.fillText(g, x, y);
      }
    }
    ctx.shadowBlur = 8;
    for (const [g, x, y, c, glow] of heads) {
      ctx.shadowColor = MX.css(glow);
      ctx.fillStyle = MX.css(c);
      ctx.fillText(g, x, y);
    }
    ctx.shadowBlur = 0;
    ctx.setTransform(m);
    RIG.pads(ctx, L);
  }, everywhere({ Code: [20, 255, 70], Head: [215, 255, 225] }));

  // Siren: an emergency light bar in three patterns of 8 seconds each: wig-wag (left red, right blue, quad
  // flashes), rotating beacons, and a takedown strobe with white. Left: the left column, cells 1–9 of the top band,
  // upper middle cell 1; right: the right column, cells 10–18, upper middle cell 3. Each half of the bottom band is a
  // light of its own, half red, half blue.
  RIG.show('siren', (t, L, K) => {
    const mode = mod(Math.floor(t / 8), 3);
    // Each side at a brightness: left (red), right (blue), the white strobe in the middle.
    const sides = (l, r, m) => {
      each(18, (i) => { L.top[i] = i < 9 ? scale(K.top.Left, l) : scale(K.top.Right, r); });
      each(6, (j) => { L.bottom[j] = j < 3 ? scale(K.bottom.Left, l) : scale(K.bottom.Right, r); });
      each(12, (i) => { L.left[i] = scale(K.left.Left, l); L.right[i] = scale(K.right.Right, r); });
      L.upper[0] = scale(K.upper.Left, l); L.upper[1] = scale(K.upper.Strobe, m); L.upper[2] = scale(K.upper.Right, r);
      L.lower[0] = scale(K.lower.Right, r); L.lower[1] = scale(K.lower.Strobe, m); L.lower[2] = scale(K.lower.Left, l);
    };
    const two = (z, l, r) => add(scale(K[z].Left, l), scale(K[z].Right, r));
    if (mode === 0) {  // wig-wag: four quick flashes a side
      const half = mod(Math.floor(t * 2), 2), q = frac(t * 2), on = q < 0.8 ? Math.exp(-frac(q * 5) * 5) : 0;
      sides(half ? 0.06 : 0.06 + 0.94 * on, half ? 0.06 + 0.94 * on : 0.06, on * 0.5);
      L.upper[3] = scale(K.upper.Strobe, frac(t * 4) < 0.15 ? 1 : 0.05);
    } else if (mode === 1) {  // rotating beacons
      const a = t * 1.6;
      each(18, (i) => { L.top[i] = two('top', comet(i / 18, a, 0.08), comet(i / 18, a + 0.5, 0.08)); });
      each(6, (j) => { L.bottom[j] = two('bottom', comet(j / 6, -a, 0.15, -1), comet(j / 6, -a + 0.5, 0.15, -1)); });
      const face = (p) => Math.pow(Math.max(0, Math.cos(TAU * p)), 8);
      each(12, (i) => {
        L.left[i] = scale(K.left.Left, 0.05 + face(a - i * 0.02));
        L.right[i] = scale(K.right.Right, 0.05 + face(a + 0.5 - i * 0.02));
      });
      each(3, (k) => { L.upper[k] = two('upper', face(a + k / 3), face(a + 0.5 + k / 3)); });
      L.upper[3] = scale(K.upper.Strobe, 0.2);
      each(3, (k) => { L.lower[k] = two('lower', face(a + k * 0.1), face(a + 0.5 + k * 0.1)); });
    } else {  // takedown: sides strobe in turn, white lights steady on the upper middle
      const ph = mod(Math.floor(t * 6), 2), f = 0.04 + 0.96 * Math.exp(-frac(t * 6) * 3);
      sides(ph ? 0.04 : f, ph ? f : 0.04, 0.8 + 0.2 * f);
      L.upper[3] = scale(K.upper.Strobe, frac(t * 6) < 0.5 ? 1 : 0.1);
    }
  }, null, (() => {
    const RED = [255, 0, 0], BLUE = [0, 40, 255];
    return {
      top: { Left: RED, Right: BLUE }, bottom: { Left: RED, Right: BLUE }, left: { Left: RED }, right: { Right: BLUE },
      upper: { Left: RED, Right: BLUE, Strobe: WHITE }, lower: { Left: RED, Right: BLUE, Strobe: WHITE },
    };
  })());

  // Reactor: the bottom band is the core glowing Cherenkov blue with a turbine blade spinning round each half,
  // energy packets climb the side columns, turbines turn round the top band, the upper middle's cells charge one
  // after another and discharge. Every 40 seconds the power climbs into an amber and then red alarm, the
  // core vents in a white flash and cools down to blue.
  RIG.show('reactor', (t, L, K) => {
    const c = mod(t, 40);
    const power = c < 28 ? 0.35 + 0.65 * c / 28 : c < 34 ? 1 : 0.35;
    const heat = c >= 28 && c < 34 ? (c - 28) / 6 : 0;
    const vent = c >= 34 ? pulse(c - 34, 0.05, 1.2) : 0;
    const blink = heat > 0 && frac(c * 1.5) > 0.5 ? 0.35 : 1;
    const tone = (z, v, light = 0) => {
      const k = K[z];
      let col = k.Glow ? mix(k.Core, k.Glow, clamp01(light)) : k.Core;
      if (heat > 0) col = mix(col, heat < 0.5 ? k.Warning : mix(k.Warning, k.Alarm, (heat - 0.5) * 2), Math.min(1, heat * 2));
      return mix(scale(col, clamp01(v) * blink), k.Vent, vent);
    };
    const throb = 0.5 + 0.5 * Math.sin(TAU * t * (0.6 + 0.8 * power));
    each(6, (j) => {
      const blade = comet(j / 6, t * 0.9, 0.2);
      L.bottom[j] = tone('bottom', 0.35 + 0.3 * throb * power + 0.6 * blade * (0.4 + 0.6 * power), blade);
    });
    ['left', 'right'].forEach((z, s) => {
      const out = L[z];
      each(12, (i) => { out[i] = tone(z, 0.22); });
      events(t, 0.35, 1, 60 + s * 5, (age) => {  // energy packets going up
        const y = age * 16 - 1;
        each(12, (i) => { out[i] = max(out[i], tone(z, (0.6 + 0.4 * power) * Math.exp(-Math.pow((i - y) * 0.9, 2)), 1)); });
      }, 0.75);
    });
    each(18, (i) => {
      const blades = comet(i / 18, t * 0.7, 0.06) + comet(i / 18, t * 0.7 + 1 / 3, 0.06) + comet(i / 18, t * 0.7 + 2 / 3, 0.06);
      L.top[i] = tone('top', 0.18 + 0.82 * Math.min(1, blades) * power, blades);
    });
    const cc = mod(t, 5) / 5, zap = cc > 0.9 ? pulse((cc - 0.9) * 5, 0.01, 0.12) : 0;
    each(3, (k) => {
      const fill = clamp01(cc * 3.6 - k);
      L.upper[k] = mix(tone('upper', 0.1 + 0.8 * fill, fill), K.upper.Vent, zap);
    });
    L.upper[3] = heat > 0 ? scale(K.upper.Alarm, blink) : tone('upper', 0.5 + 0.2 * throb);
    each(3, (k) => { L.lower[k] = tone('lower', 0.3 + 0.15 * noise(t * 3 + k * 4)); });
  }, null, (() => {
    const all = { Core: [0, 90, 255], Glow: [80, 230, 255], Warning: [255, 140, 0], Alarm: [255, 0, 0], Vent: WHITE };
    const { Glow, ...noGlow } = all;  // the lower middle never gets the bright blue
    return { ...everywhere(all), lower: noGlow };
  })());

  // Tesla: everything hums violet, sparks crackle round the top band, arcs jump between the side columns and across
  // the upper middle, the bottom band is the coil's crown with a corona, the upper middle's fourth cell charges up,
  // and every 12 seconds the coil fires a discharge through the whole scene.
  RIG.show('tesla', (t, L, K) => {
    const hum = (n) => 0.7 + 0.3 * noise(t * 22 + n * 3.3);
    let n = 0;
    for (const k in L) L[k] = L[k].map(() => scale(K[k].Hum, 0.28 * hum(n++)));
    const crackle = (age, id, life) => (noise(age * 70 + id) > 0.35 ? 1 : 0.25) * (1 - age / life);
    each(6, (j) => { L.bottom[j] = scale(K.bottom.Hum, 0.45 * hum(j + 50)); });
    events(t, 0.09, 0.2, 11, (age, id) => {  // the corona
      const j0 = Math.floor(hash(id + 1) * 6), v = crackle(age, id, 0.2);
      for (let d = -1; d <= 1; d++) {
        L.bottom[mod(j0 + d, 6)] = max(L.bottom[mod(j0 + d, 6)], scale(d ? K.bottom.Spark : K.bottom.Arc, v * (d ? 0.6 : 1)));
      }
    }, 0.7);
    events(t, 0.16, 0.25, 21, (age, id) => {  // sparks round the top band
      const i0 = Math.floor(hash(id + 1) * 18), len = 2 + Math.floor(hash(id + 2) * 3), v = crackle(age, id, 0.25);
      for (let d = 0; d < len; d++) L.top[mod(i0 + d, 18)] = max(L.top[mod(i0 + d, 18)], scale(d % 2 ? K.top.Spark : K.top.Arc, v));
    }, 0.8);
    events(t, 0.6, 0.3, 31, (age, id) => {  // an arc between the side columns, over the upper middle
      const y = hash(id + 1) * 11, v = crackle(age, id, 0.3);
      each(12, (i) => {
        const a = v * Math.exp(-Math.pow((i - y) * 1.3, 2));
        L.left[i] = max(L.left[i], scale(K.left.Arc, a));
        L.right[i] = max(L.right[i], scale(K.right.Arc, a));
      });
      each(3, (k) => { L.upper[k] = max(L.upper[k], scale(K.upper.Spark, v * (noise(age * 50 + k * 9) > 0.4 ? 1 : 0.2))); });
    }, 0.85);
    L.upper[3] = scale(mix(K.upper.Hum, K.upper.Arc, mod(t, 12) / 12), 0.3 + 0.7 * mod(t, 12) / 12);
    each(3, (k) => { L.lower[k] = scale(K.lower.Hum, 0.35 * hum(k + 70) + 0.25 * Math.max(0, noise(t * 9 + k) - 0.6)); });
    const dt = mod(t, 12) - 11;  // the discharge, in the twelfth second
    const zap = (delay) => {
      const a = dt - delay;
      return a < 0 || a > 0.5 ? 0 : (noise(a * 60 + delay * 99) > 0.3 ? 1 : 0.3) * (1 - a / 0.5);
    };
    each(6, (j) => { L.bottom[j] = max(L.bottom[j], scale(K.bottom.Arc, zap(0))); });
    each(12, (i) => {
      const z = zap(0.05 + i * 0.012);
      L.left[i] = max(L.left[i], scale(K.left.Arc, z));
      L.right[i] = max(L.right[i], scale(K.right.Arc, z));
    });
    each(4, (k) => { L.upper[k] = max(L.upper[k], scale(K.upper.Arc, zap(0.2 + k * 0.02))); });
    each(18, (i) => { L.top[i] = max(L.top[i], scale(K.top.Arc, zap(0.25 + 0.003 * i))); });
    each(3, (k) => { L.lower[k] = max(L.lower[k], scale(K.lower.Arc, zap(0.32))); });
  }, null, (() => {
    const HUM = [100, 0, 220], ARC = [235, 220, 255], SPARK = [120, 150, 255];
    const three = { Hum: HUM, Arc: ARC, Spark: SPARK }, two = { Hum: HUM, Arc: ARC };
    return { top: three, bottom: three, left: two, right: two, upper: three, lower: two };
  })());

  // ---------- Sharp shows: each cell a square of flat colour that switches in steps, never blending ----------

  const PAL = [[255, 0, 0], [255, 110, 0], [255, 230, 0], [0, 255, 40], [0, 220, 255], [0, 40, 255], [170, 0, 255],
    [255, 0, 170]];
  const RAINBOW = [PAL[0], PAL[1], PAL[2], PAL[3], PAL[5], PAL[6]];
  const OFF = [0, 0, 0], GREY = [60, 60, 60];
  const pixel = (name, fn) => RIG.show(name, fn, RIG.cells);

  // Rainbow: six colours in steps, six steps a second. A rainbow turns round the top band and the other way round
  // each half of the bottom band, stripes march up one side column and down the other, the upper and lower middle
  // step through the colours, always the same way.
  pixel('rainbow', (t, L) => {
    const s = Math.floor(t * 6);
    const c = (n) => RAINBOW[mod(n, 6)];
    each(18, (i) => { L.top[i] = c(Math.floor((i + s) / 3)); });
    each(6, (j) => { L.bottom[j] = c(j - s); });
    each(12, (i) => { L.left[i] = c(Math.floor((i - s) / 2)); L.right[i] = c(Math.floor((i + s) / 2)); });
    each(3, (k) => { L.upper[k] = c(k + s); });
    L.upper[3] = c(Math.floor(s / 6));
    each(3, (k) => { L.lower[k] = c(k * 2 + Math.floor(s / 3)); });
  });

  // Stack: blocks of one to three cells fall down each side column, ten steps a second, and pile up; when the
  // next one does not fit, the pile flashes and clears. The top band fills as the piles grow, the bottom band flashes
  // each landing block's colour, the upper middle's three cells show the next three blocks of the left column, its
  // fourth cell the one falling on the right, the lower middle the colours on top of the piles.
  // Where a pile stands at time t (pure: worked out from the start of its minute).
  const stack = (t, seed) => {
    const tick = Math.floor(t * 10), round = Math.floor(tick / 600), k = tick - round * 600;
    const block = (n) => [1 + Math.floor(hash(seed + round * 41.3 + n * 7.7) * 3),
      PAL[Math.floor(hash(seed + round * 17.9 + n * 3.1) * 8)]];
    let pile = [], at = 0, n = 0, landed = -99, last = OFF;
    for (;;) {
      const [size, colour] = block(n);
      const next = [block(n)[1], block(n + 1)[1], block(n + 2)[1]];
      if (pile.length + size > 12) {  // full: three flashes, then cleared
        if (k < at + 6) return { pile, falling: null, flash: (k - at) % 2 === 0, next, since: k - landed, last };
        pile = [];
        at += 8;
        continue;
      }
      const steps = 12 - size - pile.length;  // from the top down onto the pile
      if (k < at + steps) {
        return { pile, falling: { bottom: 12 - size - (k - at), size, colour }, flash: false, next, since: k - landed, last };
      }
      for (let i = 0; i < size; i++) pile.push(colour);
      landed = at + steps;
      last = colour;
      at += steps + 2;
      n++;
    }
  };
  pixel('stack', (t, L) => {
    const S = [stack(t, 1.3), stack(t + 0.35, 9.7)];
    [L.left, L.right].forEach((out, s) => {
      const { pile, falling, flash } = S[s];
      each(12, (i) => {
        if (i < pile.length) out[i] = flash ? WHITE : pile[i];
        else if (falling && i >= falling.bottom && i < falling.bottom + falling.size) out[i] = falling.colour;
        else out[i] = OFF;
      });
    });
    const top = (s) => S[s].pile[S[s].pile.length - 1] || OFF;
    const fill = (s) => Math.min(9, Math.round(9 * S[s].pile.length / 10));  // full from 10 cells up
    each(9, (i) => { L.top[i] = i < fill(0) ? top(0) : OFF; L.top[17 - i] = i < fill(1) ? top(1) : OFF; });
    each(6, (j) => {
      const s = j < 3 ? 0 : 1;
      L.bottom[j] = S[s].since < 3 ? S[s].last : S[s].flash ? WHITE : GREY;
    });
    each(3, (k) => { L.upper[k] = S[0].next[k]; });
    L.upper[3] = S[1].falling ? S[1].falling.colour : WHITE;
    L.lower[0] = top(1);
    L.lower[1] = S[0].falling ? S[0].falling.colour : WHITE;
    L.lower[2] = top(0);
  });

  // Confetti: cells keep switching to random colours, about one in twelve each tenth of a second, and hold
  // them; every 8 seconds everything blinks twice in one colour.
  pixel('confetti', (t, L) => {
    const tick = Math.floor(t * 10);
    let n = 0;
    for (const key in L) {
      L[key] = L[key].map(() => {
        const id = n++;
        for (let k = tick; k > tick - 120; k--) {
          if (hash(id * 13.1 + k * 0.737) < 0.08) return PAL[Math.floor(hash(id * 7.7 + k * 1.31) * 8)];
        }
        return PAL[id % 8];
      });
    }
    const s = mod(tick, 80);
    if (s < 4) {
      const c = PAL[mod(Math.floor(tick / 80) * 3, 8)];
      for (const key in L) L[key] = L[key].map(() => (s % 2 ? OFF : c));
    }
  });

  // Checker: two colours alternate cell by cell, in pairs or in threes, shifting one step on every beat
  // (120 bpm); every 2 seconds the next pair of colours and the next size.
  pixel('checker', (t, L) => {
    const beat = Math.floor(t * 2), n = Math.floor(t / 2);
    const A = PAL[mod(n * 5, 8)], B = PAL[mod(n * 5 + 3, 8)], size = [1, 2, 3][mod(n, 3)];
    const pick = (i) => (mod(Math.floor((i + beat) / size), 2) ? A : B);
    each(18, (i) => { L.top[i] = pick(i); });
    each(6, (j) => { L.bottom[j] = pick(j + 1); });
    each(12, (i) => { L.left[i] = pick(i); L.right[i] = pick(i + 1); });
    each(4, (k) => { L.upper[k] = pick(k); });
    each(3, (k) => { L.lower[k] = pick(k + 1); });
  });

  // Conveyor: a full checkerboard of two colours a zone, every other cell, sliding four steps a second: left to
  // right along the top band, each bottom half and the upper middle, right to left along the lower middle; up the
  // left column, down the right one. The upper middle's fourth cell switches between its two colours every second.
  RIG.show('conveyor', (t, L, K) => {
    const s = Math.floor(t * 4);
    const two = (z, n) => (mod(n, 2) ? K[z].Second : K[z].First);
    each(18, (i) => { L.top[i] = two('top', i - s); });             // cell 1 on the left
    each(6, (j) => { L.bottom[j] = two('bottom', j - s); });        // cells 7–12 repeat 1–6
    each(12, (i) => {                                                 // cell 1 at the bottom
      L.left[i] = two('left', i - s);
      L.right[i] = two('right', i + s);
    });
    each(3, (k) => { L.upper[k] = two('upper', k - s); });          // left to right
    L.upper[3] = two('upper', Math.floor(t));
    each(3, (k) => { L.lower[k] = two('lower', (2 - k) - s); });    // cell 1 on the right
  }, RIG.cells, {
    top: { First: [0, 220, 255], Second: [255, 0, 170] },
    bottom: { First: [255, 0, 170], Second: [0, 220, 255] },
    left: { First: [255, 110, 0], Second: [170, 0, 255] },
    right: { First: [170, 0, 255], Second: [255, 110, 0] },
    upper: { First: [0, 255, 40], Second: [0, 40, 255] },
    lower: { First: [255, 230, 0], Second: [0, 40, 255] },
  });

  // Static: every cell its own colour, still, all 12 of the bottom band too. Each zone starts as a rainbow along its
  // cells (the side columns from the bottom up, the bottom halves alike); every colour can be set in the Map tab, with
  // the button on its cell.
  const perLed = (n, from, period = n) => {
    const pal = {};
    each(n, (i) => { pal['LED ' + (i + 1)] = hsv(from + (i % period) / period); });
    return pal;
  };
  RIG.show('static', (t, L, K) => {
    for (const z of ['top', 'bottom', 'left', 'right', 'upper', 'lower']) {
      each(L[z].length, (i) => { L[z][i] = K[z]['LED ' + (i + 1)]; });
    }
  }, RIG.cells, {
    top: perLed(18, 0), bottom: perLed(12, 0.5, 6), left: perLed(12, 0.1), right: perLed(12, 0.6), upper: perLed(4, 0.3),
    lower: perLed(3, 0.8),
  });
})();
