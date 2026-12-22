#pragma once
// The device support of OpenRGB, built into RGBoris (third_party/openrgb). This header keeps OpenRGB's own headers
// out of the rest of the program: it only speaks in RGBoris's Device and Module terms.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "devices/device.h"

struct OpenRgbOptions {
    std::wstring configDir;                          // OpenRGB's own settings and log (instead of %APPDATA%\OpenRGB)
    std::vector<std::pair<uint16_t, int>> hidIgnore; // USB vendor, product (-1 = any): OpenRGB never sees them
};

// Starts detection on its own thread; `done` runs on that thread when it has finished.
void OpenRgbDetect(const OpenRgbOptions& options, std::function<void()> done);

// After `done`: one Device for each controller found, each with a module per zone. Call once.
std::vector<std::unique_ptr<Device>> OpenRgbTakeDevices();

// At exit, after the devices' runners have stopped.
void OpenRgbShutdown();
