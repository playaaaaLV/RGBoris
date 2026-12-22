# HTML map format

A map is a plain HTML file. RGBoris opens it in an embedded Edge (WebView2) at **320×200 CSS pixels** and reads
the colour under every LED. Everything that a browser can do works: CSS gradients and animations, `<canvas>`, SVG,
JavaScript.

## Rules

- Fill the whole area: `html, body { margin: 0; width: 100vw; height: 100vh; overflow: hidden; }`.
  Use `vw`/`vh` or `%` rather than pixels, so the map looks the same in the window and in the capture.
- Use a black background (`#000`): black means that the LED is off.
- Do not load fonts, scripts or images from the internet (at logon the network may not be up yet). Files in the
  same folder as the map can be referenced by a relative path.
- For `<canvas>`: make the canvas `innerWidth × innerHeight` in size (multiplied by `devicePixelRatio`) and animate
  with `requestAnimationFrame`.
- No sound, clicks or input: nobody but RGBoris sees the map.
- RGBoris reloads the map within a second after its HTML file is saved; no restart is needed. It watches only the
  HTML file. After you change a script or an image that the map uses, save the HTML file again.

## A minimal map

```html
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<style>
  html, body { margin: 0; width: 100vw; height: 100vh; overflow: hidden; }
  body {
    background: linear-gradient(90deg, #0028ff, #aa00ff, #0028ff) 0 0 / 200% 100%;
    animation: slide 8s linear infinite;
  }
  @keyframes slide { to { background-position: -200% 0; } }
</style>
</head>
<body></body>
</html>
```

## Where to put it

Put the file in `Documents\RGBoris\Maps\`, click the map name in the window to choose it, and click
**New preset** to keep it.

## Frames and zones

Frame coordinates use the same 320×200 units (Y axis down). A map does not know which devices there are: it paints
the area, and the frames that you place on it decide which LED takes which colour. A map can be abstract (waves,
gradients over the whole area), or it can have zones of its own on which you place frames.

## The six-zone shows

All bundled maps except `40-ambient.html` are shows that run on two scripts, `rig.js` and `rig-shows.js`. The
bundled maps are in `Documents\RGBoris\Maps` (in the source tree: `maps`).

`rig.js` is a layout of six zones. Each zone consists of cells, and a show puts a colour into each cell: the **top**
band (18 cells in a row) and the **bottom** band (two halves of 6 cells; the right half repeats the left one,
except in a show that has one colour per cell), both 36 units high; between them, the **left** and **right**
columns (12 cells each, cell 1 at the bottom) in the outer thirds; and in the middle third, the **upper** middle
(three cells in a row and a fourth above the right one) and the **lower** middle (three cells, cell 1 on the
right). Put frames on the zones: a frame that lies across a zone's cells gets their colours one after another,
with blending in between.

`rig-shows.js` holds the shows. A new show is a function of time added there (`RIG.show('name', (t, L) => { ... })`,
see the comments in both files) and a small map page that runs it, like `10-heartbeat.html`. A show can also draw the
map itself, as Matrix does with its symbols; it then finishes by putting each cell's colour on that cell's point
with `RIG.pads`. The sharp shows (Rainbow, Stack, Confetti, Checker, Conveyor and Static) paint with `RIG.cells`:
a square of flat colour for each cell.

## Prompt template for generating a map

```text
Make one self-contained HTML file: a lighting map for RGBoris.
Requirements:
- area 320×200 CSS pixels, everything stretched to 100vw × 100vh, margin 0, overflow hidden;
- black background; no external resources (CDN, fonts, images from the web);
- saturated colours, no details thinner than about 5% of the width (an LED grid samples them);
- smooth animation with a 5–20 second cycle; CSS animations or canvas + requestAnimationFrame
  (canvas = innerWidth × innerHeight × devicePixelRatio);
- no text, sound or interaction.
Idea: <describe the effect, e.g. "a slow wave from blue to violet left to right,
with sparks running towards each other along the top and bottom bands (y 0–36 and 164–200)">.
```

## Mirroring the screen

If a map has `<meta name="rgboris" content="screen">` in its head, RGBoris does not use the page's picture. It
lights the LEDs from a shrunken copy of the main screen instead, stretched over the whole map (`40-ambient.html`).
Each LED takes the colour of the screen under its point, blended smoothly.

## Speed and colours (the Map tab)

While it loads, a map can tell RGBoris which settings it offers. For a map that sends nothing, the Map tab shows
only the overall brightness.

```js
chrome.webview.postMessage({ type: 'map', animated: true, zones: [
  { id: 'top', name: 'Top', area: [0, 0, 320, 36], colors: [['Left', '#ff0000'], ['Right', '#0028ff']] },
  { id: 'middle', name: 'Middle', area: [107, 36, 107, 64], colors: [['Strobe', '#ffffff']] },
] });
```

`animated` shows the speed slider. `zones` are parts of the map, regardless of which frames are placed on them. A
map can have up to 24 zones. Each zone has:

- an `id`: letters, digits, `-` and `_`, at most 32 characters, different for each zone;
- a `name`, which is shown on its buttons;
- its `area` `[x, y, w, h]` in map pixels. The colour buttons are placed in its lower right corner. Without `area`,
  or with an `area` that does not lie inside the map, the zone is the whole map;
- its `colors`: 1 to 24 pairs of a name and the map's own value. A name has at most 24 bytes and is used only once
  in the zone. A value is written as `#rrggbb`.

RGBoris ignores a zone that does not keep to these rules.

RGBoris answers with `{type: 'params', speed, colors}` and sends this message again on every change. `speed` is
0.25–4. `colors` holds only the colours that the user changed, for example `{top: {Left: '#00ff00'}}`. Both are
stored in the preset. Listen with `chrome.webview.addEventListener('message', (e) => ...)`.

Put `<meta name="rgboris" content="colours">` in the head of a map whose colours can be set: its presets then get
the palette mark in the list. RGBoris reads this tag from the file, without running the map. It looks for exactly
this text, and the same applies to the `screen` tag above: keep the double quotes, the order of the attributes
and the spelling `colours`.

Shows made with `rig.js` do all of this themselves. Speed is built in. A show names its colours in the last
argument of `RIG.show(name, fn, painter, { top: { Left: [255, 0, 0] }, ... })` (zones `top`, `bottom`, `left`,
`right`, `upper`, `lower`) and reads them each frame from `K` in `fn(t, L, K)`. The bundled shows use at most
5 colours per zone.

A static map with one colour per cell (colour names `LED 1`, `LED 2`, ..., up to 24 per zone) runs as
`RIG.run(name, { animated: false, perLed: true })`. It has no speed setting, and all 12 cells of the bottom band
are independent. Each of its zones also gets `cells: {name: [x, y, w, h]}`, which gives the position of each
colour's cell (`01-static-sectors.html`).

A colour's button is placed in the lower right corner of what it colours: a zone's colours together in the zone's
corner, and a cell's colour in that cell's corner.
