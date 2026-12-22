/* RGBoris driver interface, version 1.

   A driver lets RGBoris light a device that OpenRGB does not support. It is a 64-bit Windows DLL with one export,
   RgborisDriverInit. It goes into the drivers folder of the RGBoris installation (C:\Program Files\RGBoris\drivers):
   RGBoris runs with administrator rights, so it loads drivers only from a folder that only administrators can
   change. RGBoris loads the drivers when it starts. An update keeps the folder; uninstalling removes it.
   DRIVERS.md explains how to write and build a driver. */
#ifndef RGBORIS_DRIVER_H
#define RGBORIS_DRIVER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RGBORIS_DRIVER_API 1

/* One LED: its position in its module's frame, 0..1 along the frame (u, left to right) and across it (v, top to
   bottom), in the device's natural orientation. */
typedef struct RgborisLed {
    float u, v;
    const char* name; /* shown on hover, e.g. "LED 1"; may be NULL */
} RgborisLed;

/* One frame on the map: a part of the device with its own LEDs (a strip, a fan, a panel). */
typedef struct RgborisModule {
    const char* id;   /* stored in presets and unique among all drivers: letters, digits, '-' and '_', at most 64
                         characters, e.g. "desk-strip" */
    const char* name; /* shown on the frame, e.g. "Desk strip" */
    int ledCount;     /* 1 to 1000 */
    const RgborisLed* leds;
    float x, y, w, h; /* the frame's default position (x, y = top left) and size on the 320 x 200 map, in map pixels;
                         a new frame goes to the first free spot on the map, and to x, y only if the map is full */
} RgborisModule;

/* A USB HID device that the driver controls: the built-in OpenRGB leaves it alone. */
typedef struct RgborisHidId {
    uint16_t vid, pid;
} RgborisHidId;

typedef struct RgborisDriver {
    int api;          /* RGBORIS_DRIVER_API */
    const char* name; /* the device, for the log */
    int moduleCount;  /* 1 to 64 */
    const RgborisModule* modules;
    int hidIdCount;
    const RgborisHidId* hidIds;

    /* Is the device connected (plugged in, switched on)? Returns 1 or 0. It must be quick and must not send anything
       to the device. RGBoris calls it when it starts and then every 5 seconds until it returns 1. From then on
       RGBoris shows the modules and drives the device until it exits, and does not call present again. */
    int (*present)(void);
    /* Opens the device and returns 1. On failure it writes a short reason (UTF-8, zero-terminated, at most errorSize
       bytes) to error and returns 0; RGBoris calls open again 5 seconds later. */
    int (*open)(char* error, int errorSize);
    /* The colours of every LED of every module, module by module in the order above, 3 bytes (R, G, B) per LED;
       ledCount is the total number of LEDs. Called for every frame (30 times a second by default), whether or not
       the colours have changed; if no new frame arrives for a second, the last one is sent again. Returns 1 on
       success and 0 on failure. After 5 failures in a row RGBoris calls close and, 2 seconds later, open. */
    int (*write)(const uint8_t* rgb, int ledCount);
    /* Closes the device. Called when RGBoris exits and when the PC goes to sleep (in both cases after one all-black
       write), and after 5 failed writes in a row. After the PC wakes up, RGBoris calls open again. */
    void (*close)(void);
} RgborisDriver;

/* Writes a line (UTF-8) into RGBoris's log. */
typedef void (*RgborisLog)(const char* text);

/* The export. api is the interface version of the running RGBoris; return NULL if the driver needs a newer one.
   The returned structure and everything it points to must stay valid while the DLL is loaded. open, write and
   close are called on one thread that RGBoris creates for this driver alone; present is called on another. */
typedef const RgborisDriver* (*RgborisDriverInitFn)(int api, RgborisLog log);
#define RGBORIS_DRIVER_INIT "RgborisDriverInit"

#ifdef __cplusplus
}
#endif

#endif
