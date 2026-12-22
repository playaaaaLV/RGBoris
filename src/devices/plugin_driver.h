#pragma once
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "../util.h"
#include "device.h"

// Drivers from DLLs in `dir` (sdk/rgboris_driver.h): one device each. `hidIds` gets the USB devices they drive,
// for OpenRGB to leave alone.
std::vector<std::unique_ptr<Device>> LoadDriverPlugins(const fs::path& dir, std::vector<std::pair<uint16_t, int>>& hidIds);
