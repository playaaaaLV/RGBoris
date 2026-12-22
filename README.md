# RGBoris

PC lighting driven by an HTML map: RGBoris renders the map (any HTML, CSS or canvas, animated or not), reads the
colour under each LED 30 times a second and sends the colours to the hardware. Each device has a frame on the map,
which you move, resize and rotate right in the window. A map together with the layout of the frames is a preset.

![Zones tab: device frames on the Rainbow map](docs/screenshots/zones.png)

![Map tab: speed, brightness and colours of the Heartbeat map](docs/screenshots/map.png)

The devices in the screenshots are virtual.

## Install

RGBoris is made for 64-bit Windows 11. It uses the Microsoft Edge WebView2 Runtime, which Windows 11 includes.

Quit SignalRGB, OpenRGB, iCUE and similar programs first: two lighting programs would overwrite each other's
colours. Then run **RGBorisSetup.exe** and confirm the administrator prompt. The setup is not signed, so Windows
may show "Windows protected your PC": click **More info**, then **Run anyway**. Setup then:

- closes RGBoris if it is running (its lights go out) and installs it in `Program Files\RGBoris`; running setup
  again updates an existing installation,
- installs [PawnIO](https://pawnio.eu) if it is missing. PawnIO is the driver that RAM modules and many
  motherboards need for their lighting. It is listed in **Settings > Apps** as a separate app. Keep it: without
  it, those devices stay dark,
- adds RGBoris to the Start menu and to **Settings > Apps** (uninstall it from there),
- registers the Task Scheduler task `RGBoris`, which starts RGBoris at logon with administrator rights and
  without further prompts (if you switched autostart off, an update leaves it off),
- starts RGBoris and opens its window.

Uninstalling RGBoris removes the program folder, including your drivers in `drivers`. It keeps your maps and
presets (`Documents\RGBoris`) and your settings and logs (`%LOCALAPPDATA%\RGBoris`). It also removes PawnIO if
this setup installed it; a PawnIO that was already installed is left in place.

## Running RGBoris

RGBoris starts in the tray. To open the window, use the tray icon or start RGBoris again: only one copy runs at
a time, so starting it a second time just opens the window of the running copy. Closing the window leaves RGBoris
running in the tray, with the lighting on. **Exit** is in the tray icon's menu. Autostart can be switched off and
on in the same menu (**Start with Windows**).

RGBoris runs with administrator rights, so Windows does not allow files to be dropped onto its window from
Explorer. Choose a map by clicking the map name instead.

## Your own presets and maps

- A **preset** is a map plus the position of each device's frame on it. Move, resize, rotate and crop the frames,
  then click **Save**. **New preset** saves the current map and frames under a new name. Presets are files in
  `Documents\RGBoris\Presets`.
- A **map** is any HTML page (CSS, canvas, animation). RGBoris renders it at 320×200, and each LED takes the
  colour under it. Put your own maps in `Documents\RGBoris\Maps` and choose one by clicking the map name. When
  you save a change to the map's HTML file, RGBoris reloads the map within a second.
- [MAP_FORMAT.md](MAP_FORMAT.md) explains how to write a map and which settings a map can offer on the Map tab.
  It also contains a prompt for having an AI write a map.
- RGBoris copies each bundled map and preset to `Documents\RGBoris` only once. After that it neither overwrites
  the file nor brings it back if you delete it, also when RGBoris is updated. You can therefore edit or delete
  the bundled maps and presets freely.

## Supported hardware

RGBoris finds the lighting in the PC by itself; nothing needs to be set up.

Devices are detected by the device support of [OpenRGB](https://gitlab.com/CalcProgrammer1/OpenRGB) 1.1, which is
built into RGBoris (there is no OpenRGB to install and no OpenRGB window or server): motherboards, ARGB strips and
fans on their headers, RAM, graphics cards, coolers, keyboards, mice, headsets and more, from most manufacturers.
Keyboards with QMK firmware and Philips Hue lights, which OpenRGB also supports, are not included.

RGBoris looks for devices once, in the background, right after it starts. A device appears on the map as soon as
it is detected. A device that is connected or switched on later is found the next time RGBoris starts (tray icon >
**Exit**, then start RGBoris again).

Each zone of a detected device gets its own frame. Until a preset is saved with it, the frame is placed in free
space on the map (or at its default position if the map is full). An ARGB header whose LED count has not been set
starts with 60 LEDs: crop the frame (✂) down to the LEDs that are actually connected.

- Logitech and Astro devices are left to Logitech G HUB if it is installed.
- If OpenRGB does not support a device, you can write your own driver for it: a small DLL that goes into
  RGBoris's `drivers` folder (see [DRIVERS.md](DRIVERS.md)). RGBoris checks every 5 seconds for a device that has
  such a driver, so this device also appears when it is switched on later.
- OpenRGB's own settings and log are in `%LOCALAPPDATA%\RGBoris\OpenRGB`.

## The window

- **Presets** (left): click a card to load that preset; each card also shows the preset's map file. A dot marks
  unsaved changes, and loading another preset asks before it discards them. **New preset** saves the current map,
  frames, speed and colours under a new name and switches to the new preset; it asks before replacing an existing
  one. **Delete preset** asks for confirmation, moves the open preset to the Recycle Bin and loads the next one;
  the last remaining preset cannot be deleted.
- **Save** (Ctrl+S) writes the current preset. **Undo** (Ctrl+Z) and **Redo** (Ctrl+Shift+Z or Ctrl+Y) step
  through the changes made to the open preset: frame moves, resizes, rotations and crops, map changes, and speed
  and colour changes (up to 200 steps). Undoing all the way back to the saved state clears the dot. Loading
  another preset clears the undo history. Renaming a module, switching it off or on and the brightness apply to
  all presets and cannot be undone.
- **Map file**: click the map name to choose the HTML file. **FPS** next to it is the current update rate.
- **Zones** and **Map** tabs (Ctrl+1, Ctrl+2): the Zones tab is for placing the device frames on the map. The Map
  tab has the brightness and the settings that the map itself offers (see the next section).
- **Module frame** (Zones tab): drag the frame to move it. Drag a corner or a side to resize it (along the
  frame's own sides if it is rotated). Just outside a corner the pointer becomes a rotation arrow: drag to rotate
  the frame to any angle (the angle is shown next to the pointer), or hold **Shift** to snap to 0°, 45°, 90° and
  so on (measured from horizontal, not from the angle at which you started). ⟳ or **R** rotates the frame by 90°.
  ✂ or **C** switches the handles to cropping: they now cut the frame instead of stretching it. The LEDs stay
  where they are, and the ones that are cut off stay dark (useful when a header has fewer LEDs than the frame).
  Dragging a handle back out brings them back. ✂ or **C** again, **Enter**, **Esc**, selecting another frame or
  switching to the Map tab ends cropping. The crop is saved with the preset.
  ✎, **F2** or a double-click on the frame's label renames the module (in all presets). An empty name restores
  the hardware name.
  The arrow keys move the selected frame by 1 unit (by 10 with Shift). **Esc** clears the selection.
  The shortcuts work in any keyboard layout.
- The dots inside a frame are the module's LEDs, shown in their current colours. Inside a frame that is not
  rotated, the LEDs are laid out in the order of the device's zone, starting with LED 1 (left to right for a
  strip).
- **Devices** (beside or below the map): green means working; red means an error, shown with its reason; grey
  means switched off. Pointing at a device highlights its frame. A click switches the module off or on (in all
  presets). A module that is switched off is dark, and its frame is removed from the map.

### Map tab: speed and colours

The map stays in the same place on both tabs. Next to it (beside it or below it, whichever leaves more room for
the map), the Zones tab lists the devices and the Map tab shows the map's settings. On the Map tab the device
frames stay on the map as grey outlines.

- A palette mark on a preset card means that the colours of that preset's map can be changed.
- **Speed** (animated maps): from ¼× to 4×, applied at once. A double-click on the slider returns it to 1×.
- **Brightness**: the brightness of all LEDs, the same for every preset (stored in settings.json as `brightness`).
  A double-click returns it to 100%.
- **Colours**: up to 5 per zone in Conveyor, Heartbeat, Inferno, Matrix, Siren and Tesla. Static has one colour
  per cell, which is set on the cell itself. The zones belong to the map, whichever devices are placed on them.
  Each zone's colours are shown in its lower right corner. A click on a colour opens the colour picker: the colour
  area, the hue slider, the eyedropper (which picks any colour on the screen) and the value as RGB, HSL or hex
  (the ⇕ button switches between them). In the colour area, the arrow keys move the point in small steps (larger
  ones with Shift). The colour is applied while you pick. A click elsewhere or **Enter** keeps it; **Esc**
  restores the previous colour.
  Maps whose colours cannot be set (Club, Rainbow, Stack, Confetti, Checker, Showreel) have only Speed and
  Brightness. Ambient has only Brightness.
- **Brush**: a click picks up the brush or puts it away. A right click chooses its colour (and picks it up). With
  the brush, a click on a colour paints it, and a stroke across several colours paints all of them (one undo step
  per stroke). **B** picks the brush up or puts it away; **Esc** puts it away.
- **Reset** returns the speed to 1× and the colours to the map's own. Speed and colours are saved with the preset
  (only the colours that you changed).

## Shows

Most of the bundled maps share one layout of six zones (`rig.js`): bands along the **top** and the **bottom** (the
bottom band consists of two halves that show the same thing, except in Static), **left** and **right** columns,
and the **upper** and **lower** middle. Put your frames on the zones you like. Each zone shows its own part of the
show. The shows are defined in `rig.js` and `rig-shows.js` in the maps folder; [MAP_FORMAT.md](MAP_FORMAT.md)
explains how to add one.

Club, Siren, Tesla and Showreel flash and strobe; Stack and Confetti flash from time to time.

| Preset | Show |
|---|---|
| **Heartbeat** | The bottom band beats (60–100 bpm); each beat runs through the zones as a wave. |
| **Inferno** | Flames climb the side columns from the hearth in the middle; the bottom is a molten core; sparks whirl around the top; a flare every 20 s. |
| **Club** | 128 bpm: a kick on the bottom band, VU meters on the side columns, a build-up with strobe and a white drop every 16 bars. |
| **Matrix** | Green symbols stream down the black map; every LED shows the stream passing over it. |
| **Siren** | Red and blue emergency lights: wig-wag, rotating beacons and takedown strobe, 8 s each. |
| **Tesla** | A violet hum with crackling sparks and arcs between the side columns; every 12 s, a discharge through everything. |
| **Showreel** | Eight shows in turn, 40 s each, with a 3 s crossfade: Vortex, Heartbeat, Matrix, Inferno, Reactor, Club, Tesla and Siren. Vortex (comets chasing around the bands, speeding up, slowing down and reversing) and Reactor (a blue core whose power climbs to a red alarm and vents in a white flash) are part of Showreel only. |
| **Static** | A fixed colour for each cell of the layout (all 12 cells of the bottom band are separate), a rainbow to start with. |

### Sharp presets

**Rainbow**, **Stack**, **Confetti**, **Checker** and **Conveyor** do no blending at all: the map shows a sharp
square of one flat colour for each cell of the layout, and the colours change in steps. (Static paints its cells
as sharp squares too.)

| Preset | Show |
|---|---|
| **Rainbow** | Six rainbow colours step around the top band and, the other way, around each half of the bottom band; stripes march up one side column and down the other. Six steps a second, always in the same direction. |
| **Stack** | Blocks fall down the side columns and pile up; a full pile flashes and clears. The upper middle shows the next blocks. |
| **Confetti** | Cells keep switching to random colours; every 8 s, everything blinks in one colour. |
| **Checker** | Two colours alternate every one, two or three cells and shift on every beat; new colours every 2 s. |
| **Conveyor** | A checkerboard of two colours in each zone slides along the zone, four steps a second. The two colours of each zone can be set on the Map tab. |

### Ambient

**Ambient** mirrors the main screen. RGBoris shrinks the screen image on the graphics card to between 48 and 95
pixels in width (60 for a screen that is 1920 or 3840 pixels wide) and stretches it over the map, so each LED
takes the colour of the part of the screen under it: a frame along the top of the map follows the top edge of the
screen, and so on. While Ambient is on, the window shows the shrunken screen image.

## Files

| What | Where |
|---|---|
| Maps | `Documents\RGBoris\Maps` |
| Presets | `Documents\RGBoris\Presets\<name>.json` |
| Settings | `%LOCALAPPDATA%\RGBoris\settings.json` |
| Log | `%LOCALAPPDATA%\RGBoris\rgboris.log` |
| Your drivers | `C:\Program Files\RGBoris\drivers` ([DRIVERS.md](DRIVERS.md)) |
| OpenRGB settings and log | `%LOCALAPPDATA%\RGBoris\OpenRGB` |

When `rgboris.log` grows beyond 2 MB, RGBoris renames it to `rgboris.log.old` (replacing the previous
`rgboris.log.old`) and starts a new log.

### settings.json

Edit it only while RGBoris is not running.

| Setting | Default | Effect |
|---|---|---|
| `fps` | 30 | Lighting update rate (5–60) |
| `brightness` | 100 | Overall brightness, % (0–100) |
| `captureScale` | 2 | Map capture sharpness, 1–4 (1 = less load, 2+ = more precise on small details) |
| `captureFormat` | `png` | Image format of the map capture: `png` (exact colours) or `jpeg` (cheaper to encode) |
| `window` | — | Last window position and maximized state (written by RGBoris) |

RGBoris also keeps its own data in this file: `lastPreset`, `names` (your names for modules), `disabled` (the
modules that are switched off) and `installed` (the bundled maps and presets that it has already copied to
`Documents\RGBoris`). If the file is not valid JSON, RGBoris renames it to `settings.json.bad` and starts with the
default settings.

## If something stays dark

- RAM or motherboard lighting is missing from the device list: these devices need PawnIO and administrator
  rights. Run RGBorisSetup.exe again; it installs PawnIO if it is missing and registers the `RGBoris` task again.
- A device was connected or switched on after RGBoris started: restart RGBoris (tray icon > **Exit**, then start
  it again).
- Another program may be holding the device (SignalRGB, iCUE, the manufacturer's own software): quit that program
  and restart RGBoris.
- A device with a red dot shows the reason next to its name. RGBoris keeps trying to connect to it.
- Details are in `rgboris.log` and in OpenRGB's own log in `%LOCALAPPDATA%\RGBoris\OpenRGB\logs`.

## Building from source

Requires Visual Studio 2022 or later with the "Desktop development with C++" workload (it includes CMake and
Ninja).

```powershell
.\build.ps1
```

The build produces the `release` folder (the program as it is installed) and `dist\RGBorisSetup.exe`. The
installer is `setup/setup.cpp`; `setup/pack.cpp` packs the release folder and PawnIO's setup into it.
`RGBorisSetup.exe --extract <folder>` only unpacks the files, for checking. The build tree goes to
`%TEMP%\RGBoris-build`. A `build.local.ps1` next to `build.ps1` can set `$build` to another folder; keep that path
short, because MSVC limits the length of object file paths.

Development switches:

- `--no-elevate` starts a test copy next to the running RGBoris. A test copy does not ask for administrator
  rights, leaves the `RGBoris` task alone, has no tray icon and sends no colours to the hardware;
- `--debug-port=9222` enables WebView2 remote debugging;
- `--show` opens the window right away.

A test copy logs to `rgboris-test.log` and keeps its own settings, maps and presets in
`%LOCALAPPDATA%\RGBoris\test` (`settings.json`, `Documents`, and OpenRGB's files in `OpenRGB`). To try frames out
without hardware, add OpenRGB's virtual devices to `test\OpenRGB\OpenRGB.json`:
`"DebugDevices": {"devices": [{"type": "keyboard"}, {"type": "dram"}]}`.

OpenRGB's sources are in `third_party/openrgb` (GPL-2.0-or-later, a few files GPL-2.0-only;
`third_party/openrgb/RGBORIS.md` lists what was left out). They are built as a library by
`cmake/openrgb/CMakeLists.txt`. RGBoris as a whole is therefore distributed under the GNU GPL version 2
([LICENSE](LICENSE)). PawnIO's library is under LGPL-2.1 (`third_party/pawnio/COPYING`); the WebView2 SDK is under
Microsoft's BSD-style licence (`third_party/webview2/LICENSE.txt`). The installed program contains these licences
as `LICENSE.txt`, `PawnIO-LICENSE.txt` and `WebView2-LICENSE.txt`.

Presets are saved as version 2 (frames are stored unrotated, together with their angle); older presets with
frames at 90° or 270° are converted when they are loaded.

The window is a WebView2 below a native caption strip with the Windows 11 Minimize, Maximize and Close buttons
(`src/win11_caption.h`); the artwork in the strip is `res/caption.png`. The icon is `res/app.ico`, made from
`res/bulb.png`. Device support comes from the OpenRGB project. RGBoris also uses the WebView2 SDK (Microsoft) and
PawnIO (namazso). The interface for your own drivers is `sdk/rgboris_driver.h`.
