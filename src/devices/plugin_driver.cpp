// Devices from driver DLLs (sdk/rgboris_driver.h, DRIVERS.md).
#include "plugin_driver.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <set>
#include <string>

#include "../../sdk/rgboris_driver.h"

namespace {

void DriverLog(const char* text) { Log("%s", text ? text : ""); }

bool ValidId(const char* id) {
    if (!id || !*id || std::strlen(id) > 64) return false;
    return std::all_of(id, id + std::strlen(id), [](char c) { return std::isalnum((unsigned char)c) || c == '-' || c == '_'; });
}

class PluginDevice : public Device {
public:
    PluginDevice(const RgborisDriver* d, std::vector<Module> modules) : d_(d), modules_(std::move(modules)) {
        for (auto& m : modules_) leds_ += (int)m.leds.size();
    }

    std::string Name() const override { return d_->name ? d_->name : "Driver"; }
    const std::vector<Module>& Modules() const override { return modules_; }
    bool Present() override { return d_->present() != 0; }

    bool Open(std::string& error) override {
        char buf[256] = {};
        if (d_->open(buf, (int)sizeof buf)) return true;
        buf[sizeof buf - 1] = 0;
        error = *buf ? buf : "the driver could not open the device";
        return false;
    }

    bool Write(const ColorFrame& frame) override {
        rgb_.assign((size_t)leds_ * 3, 0);
        size_t at = 0;
        for (auto& m : modules_) {
            const auto& c = ColorsFor(frame, m.id);
            for (size_t i = 0; i < m.leds.size(); ++i, at += 3) {
                Rgb col = ColorAt(c, i);
                rgb_[at] = col.r;
                rgb_[at + 1] = col.g;
                rgb_[at + 2] = col.b;
            }
        }
        return d_->write(rgb_.data(), leds_) != 0;
    }

    void Close() override { d_->close(); }

private:
    const RgborisDriver* d_;
    std::vector<Module> modules_;
    int leds_ = 0;
    std::vector<uint8_t> rgb_;
};

// The driver's modules as RGBoris's, or an error.
std::string ReadModules(const RgborisDriver* d, std::vector<Module>& out) {
    if (!d->present || !d->open || !d->write || !d->close) return "a function is missing";
    if (d->moduleCount < 1 || d->moduleCount > 64 || !d->modules) return "no modules";
    if (d->hidIdCount < 0 || (d->hidIdCount && !d->hidIds)) return "bad HID id list";
    for (int i = 0; i < d->moduleCount; ++i) {
        const RgborisModule& m = d->modules[i];
        if (!ValidId(m.id)) return "a module id is not letters, digits, '-' or '_'";
        if (m.ledCount < 1 || m.ledCount > 1000 || !m.leds) return std::string("module ") + m.id + " has no LEDs";
        Module mod;
        mod.id = m.id;
        mod.name = m.name && *m.name ? m.name : m.id;
        for (int k = 0; k < m.ledCount; ++k) {
            const RgborisLed& l = m.leds[k];
            float u = std::isfinite(l.u) ? std::clamp(l.u, 0.f, 1.f) : 0.5f, v = std::isfinite(l.v) ? std::clamp(l.v, 0.f, 1.f) : 0.5f;
            mod.leds.push_back({u, v, l.name ? l.name : "LED " + std::to_string(k + 1)});
        }
        float w = std::isfinite(m.w) ? std::clamp(m.w, 4.f, kMapW) : 40.f, h = std::isfinite(m.h) ? std::clamp(m.h, 4.f, kMapH) : 20.f;
        float x = std::isfinite(m.x) ? std::clamp(m.x, 0.f, kMapW - w) : 0.f, y = std::isfinite(m.y) ? std::clamp(m.y, 0.f, kMapH - h) : 0.f;
        mod.defaultRect = {x, y, w, h, 0};
        out.push_back(std::move(mod));
    }
    return {};
}

}  // namespace

std::vector<std::unique_ptr<Device>> LoadDriverPlugins(const fs::path& dir, std::vector<std::pair<uint16_t, int>>& hidIds) {
    std::vector<std::unique_ptr<Device>> out;
    std::set<std::string> taken;  // module ids of the drivers loaded so far
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {  // never throws: a start must not end here
        const fs::directory_entry& e = *it;
        std::error_code ignored;
        if (!e.is_regular_file(ignored) || _wcsicmp(e.path().extension().c_str(), L".dll") != 0) continue;
        std::string file = Narrow(e.path().filename().wstring());
        // Its own folder first for the DLLs it needs, then the system's.
        HMODULE lib = LoadLibraryExW(e.path().c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!lib) {
            Log("Driver %s: cannot load (error %lu)", file.c_str(), GetLastError());
            continue;
        }
        auto init = (RgborisDriverInitFn)GetProcAddress(lib, RGBORIS_DRIVER_INIT);
        const RgborisDriver* d = init ? init(RGBORIS_DRIVER_API, DriverLog) : nullptr;
        std::vector<Module> modules;
        std::string problem = !init ? "no " RGBORIS_DRIVER_INIT " export"
                              : !d ? "the driver declined (it may need a newer RGBoris)"
                              : d->api != RGBORIS_DRIVER_API ? "made for driver API " + std::to_string(d->api)
                              : ReadModules(d, modules);
        for (auto& m : modules)
            if (problem.empty() && taken.count(m.id)) problem = "module id " + m.id + " is taken by another driver";
        if (!problem.empty()) {
            Log("Driver %s: %s", file.c_str(), problem.c_str());
            FreeLibrary(lib);
            continue;
        }
        for (auto& m : modules) taken.insert(m.id);
        for (int i = 0; i < d->hidIdCount; ++i) hidIds.push_back({d->hidIds[i].vid, d->hidIds[i].pid});
        Log("Driver %s: %s, %d module(s)", file.c_str(), d->name ? d->name : "", (int)modules.size());
        out.push_back(std::make_unique<PluginDevice>(d, std::move(modules)));  // the DLL stays loaded until RGBoris exits
    }
    return out;
}
