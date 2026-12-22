#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct Rgb {
    uint8_t r = 0, g = 0, b = 0;
    bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; }
    bool operator!=(const Rgb& o) const { return !(*this == o); }
};

// Map units: the HTML map is a 320 x 200 CSS-pixel viewport.
constexpr float kMapW = 320.f;
constexpr float kMapH = 200.f;

// The frame unrotated (w along the device's u axis, h along v), then turned clockwise about its centre.
// A crop keeps the part [cropL, cropR] x [cropT, cropB] of the module's u/v square: the frame shows only that part,
// and LEDs outside it stay dark.
struct MapRect {
    float x = 0, y = 0, w = 10, h = 10;
    float rot = 0;  // degrees, 0 <= rot < 360
    float cropL = 0, cropT = 0, cropR = 1, cropB = 1;
    bool Cropped() const { return cropL > 0 || cropT > 0 || cropR < 1 || cropB < 1; }
};

struct LedPos {
    float u, v;  // 0..1 inside the module frame, device's natural orientation
    std::string name;
};

// One frame on the map: a physical lighting module (a zone of an OpenRGB device, or of a driver DLL's device).
struct Module {
    std::string id;
    std::string name;
    std::vector<LedPos> leds;
    MapRect defaultRect;
};

using ColorFrame = std::map<std::string, std::vector<Rgb>>;  // module id -> LED colors

// A physical device driving one or more modules. Open/Write/Close run on the device's own thread.
class Device {
public:
    virtual ~Device() = default;
    virtual std::string Name() const = 0;
    virtual const std::vector<Module>& Modules() const = 0;
    virtual bool Open(std::string& error) = 0;
    virtual bool Write(const ColorFrame& frame) = 0;
    virtual void Close() = 0;
    // Problem with a single module after a successful Open (e.g. second RAM stick missing). Empty = fine.
    virtual std::string ModuleProblem(const std::string& /*moduleId*/) const { return {}; }
    // The hardware is in this PC (or plugged in, or switched on): a quick look that sends nothing to it, on the main
    // thread. Until then the device's modules are not shown and it is not driven.
    virtual bool Present() { return true; }
};

inline const std::vector<Rgb>& ColorsFor(const ColorFrame& f, const std::string& id) {
    static const std::vector<Rgb> empty;
    auto it = f.find(id);
    return it == f.end() ? empty : it->second;
}

inline Rgb ColorAt(const std::vector<Rgb>& v, size_t i) { return i < v.size() ? v[i] : Rgb{}; }
