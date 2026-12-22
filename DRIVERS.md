# Your own drivers

RGBoris lights every device that its built-in OpenRGB supports. For a device that OpenRGB does not support, you
can write a driver: a small 64-bit DLL that RGBoris loads when it starts and then drives like any other device,
with its own frames on the map.

## Where it goes

Put the DLL in `C:\Program Files\RGBoris\drivers\` (create the folder if it does not exist; this needs
administrator rights). RGBoris runs with administrator rights, so it loads drivers only from this folder, which
ordinary programs cannot write to.

- RGBoris loads drivers only when it starts, and it keeps each DLL open until it exits. To install a new or
  changed driver, quit RGBoris (tray icon > **Exit**), replace the DLL and start RGBoris again.
- RGBoris tries to load every `.dll` file in the folder as a driver.
- Updating RGBoris keeps the folder. Uninstalling RGBoris removes it, so keep a copy of your DLL somewhere else.
- RGBoris writes what it did with each driver to its log, `%LOCALAPPDATA%\RGBoris\rgboris.log`: search for
  `Driver` followed by the file name of the DLL. Later messages about the device (opened, open failed, write
  failed) are logged under the device name that the driver reports.

## The interface

The interface is a single plain C header, `rgboris_driver.h`. It is installed with RGBoris
(`C:\Program Files\RGBoris\sdk\rgboris_driver.h`) and is in the source tree as
[`sdk/rgboris_driver.h`](sdk/rgboris_driver.h). The DLL exports one function, `RgborisDriverInit`. It returns a
structure that describes the device and points to four functions. The structure and everything it points to must
stay valid for as long as the DLL is loaded.

**Modules** are the frames that the device gets on the map. A driver has 1 to 64 modules. Each module has:

- an `id`, which presets use to remember the frame: letters, digits, `-` and `_`, at most 64 characters, and
  different from the module ids of all other drivers;
- a `name`, which is shown on the frame;
- 1 to 1000 LEDs, each with its position within the frame: `u` from 0 to 1 along the frame (left to right) and
  `v` from 0 to 1 across it (top to bottom);
- the frame's default size and position on the 320×200 map. RGBoris puts a new frame in the first free spot on
  the map and uses the default position only if the map is full.

**HID ids** are the USB devices (vendor id, product id) that the driver controls. The built-in OpenRGB leaves
these devices alone, so it never writes to a device that your driver controls.

The four functions:

- `present()` tells RGBoris whether the device is connected. RGBoris calls it when it starts and then every
  5 seconds until it returns 1. From then on the device stays on the map and RGBoris drives it until RGBoris
  exits; `present()` is not called again. It must be quick and must not send anything to the device.
- `open()` opens the device and returns 1. If it fails, it returns 0 and writes a short reason (UTF-8) to `error`,
  a buffer of `errorSize` bytes (256). RGBoris shows the reason next to the device and calls `open()` again
  5 seconds later.
- `write()` receives the colours of all LEDs, module by module in the order of the module list, 3 bytes (R, G, B)
  per LED. RGBoris calls it for every frame (30 times a second, unless the `fps` setting was changed), whether
  or not the colours have changed. If no new frame arrives for a second, the last one is sent again. `write()`
  returns 1 on success and 0 on failure. After five failures in a row, RGBoris calls `close()` and, 2 seconds
  later, `open()` again.
- `close()` closes the device. Before RGBoris exits and before the PC goes to sleep, RGBoris sends one all-black
  frame and then calls `close()`. After the PC wakes up, it calls `open()` again.

`open()`, `write()` and `close()` are called on a thread that RGBoris creates for this driver alone. `present()`
is called on another thread.

`RgborisDriverInit` also receives `log`, a function that writes a line (UTF-8) to RGBoris's log.

RGBoris does not use a driver, and writes the reason to the log, if the DLL has no `RgborisDriverInit` export, if
`RgborisDriverInit` returns NULL, if the `api` field is not `RGBORIS_DRIVER_API`, if one of the four functions is
missing, or if the modules do not keep to the limits above.

## A minimal driver

```c
#include "rgboris_driver.h"

static const RgborisLed leds[4] = {{0.125f, 0.5f, "LED 1"}, {0.375f, 0.5f, "LED 2"},
                                   {0.625f, 0.5f, "LED 3"}, {0.875f, 0.5f, "LED 4"}};
static const RgborisModule modules[] = {{"my-strip", "My strip", 4, leds, 20, 20, 120, 12}};
static const RgborisHidId hid[] = {{0x1234, 0x5678}};

static int present(void) { return 1; /* look for the device, e.g. with SetupAPI */ }
static int open_device(char* error, int size) { return 1; /* open it; on failure write why into error */ }
static int write_colors(const uint8_t* rgb, int count) { return 1; /* send count colours, rgb[3*i..3*i+2] */ }
static void close_device(void) {}

static const RgborisDriver driver = {RGBORIS_DRIVER_API, "My strip", 1, modules, 1, hid,
                                     present, open_device, write_colors, close_device};

__declspec(dllexport) const RgborisDriver* RgborisDriverInit(int api, RgborisLog log) {
    return api >= RGBORIS_DRIVER_API ? &driver : 0;
}
```

In a C++ source file, declare the export as `extern "C" __declspec(dllexport)`.

Copy `rgboris_driver.h` next to the source file and build a 64-bit DLL, for example from a Visual Studio
"x64 Native Tools" command prompt:

```bat
cl /O2 /MT /LD my_strip.c /Fe:MyStrip.dll
```

`/MT` links the C runtime into the DLL, so the DLL does not depend on anything that a clean Windows installation
lacks.
