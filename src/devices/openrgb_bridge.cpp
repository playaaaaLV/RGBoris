// RGBoris <-> OpenRGB. Built inside the openrgb_core library (cmake/openrgb/CMakeLists.txt) with OpenRGB's settings.
// OpenRGB runs without its window, server or plugins: RGBoris uses only its detection and its device controllers.
#include "devices/openrgb_bridge.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

#include "DetectionManager.h"
#include "LogManager.h"
#include "RGBController.h"
#include "ResourceManager.h"
#include "SettingsManager.h"

void OpenRgbSetHidIgnore(const std::vector<std::pair<unsigned short, int>>& ignore);  // openrgb_hid_filter.cpp

// OpenRGB's command line is not built in; ResourceManager calls this only when asked to apply its options.
unsigned int cli_post_detection() { return 0; }

namespace {

std::mutex gLock;
std::vector<RGBController*> gFound;
bool gStarted = false;

std::string Hex32(const std::string& s) {
    uint32_t h = 2166136261u;  // FNV-1a: a short id that stays the same while the device stays where it is
    for (unsigned char c : s) h = (h ^ c) * 16777619u;
    char buf[16];
    snprintf(buf, sizeof buf, "%08x", h);
    return buf;
}

// A frame for each zone, laid out down the left of the map until the user moves it.
struct Placer {
    float x = 10, y = 40, colW = 0;
    MapRect Next(float w, float h) {
        if (y + h > kMapH - 10 && y > 40) {
            x += colW + 10;
            y = 40;
            colW = 0;
        }
        MapRect r;
        r.x = std::min(x, kMapW - w - 4);
        r.y = y;
        r.w = w;
        r.h = h;
        y += h + 16;
        colW = std::max(colW, w);
        return r;
    }
};

class OpenRgbDevice : public Device {
public:
    OpenRgbDevice(RGBController* c, Placer& place) : c_(c) {
        std::string base = "orgb-" + Hex32(c->GetName() + "|" + c->GetLocation() + "|" + c->GetSerial());
        unsigned zones = c->GetZoneCount();
        for (unsigned z = 0; z < zones; ++z) {
            unsigned n = c->GetLEDsInZone(z);
            if (n == 0) continue;
            Module m;
            m.id = base + "-" + std::to_string(z);
            m.name = zones > 1 ? c->GetName() + " - " + c->GetZoneName(z) : c->GetName();
            m.leds = Layout(z, n);
            m.defaultRect = DefaultRect(z, n, place);
            zones_.push_back(z);
            modules_.push_back(std::move(m));
        }
    }

    bool Empty() const { return modules_.empty(); }
    std::string Name() const override { return c_->GetName(); }
    const std::vector<Module>& Modules() const override { return modules_; }

    bool Open(std::string& error) override {
        c_->SetCustomMode();  // the device's direct mode: colours sent by the host
        c_->UpdateMode();
        (void)error;
        return true;
    }

    bool Write(const ColorFrame& frame) override {
        for (size_t k = 0; k < modules_.size(); ++k) {
            const auto& cols = ColorsFor(frame, modules_[k].id);
            unsigned z = zones_[k], start = c_->GetZoneStartIndex(z), n = c_->GetLEDsInZone(z);
            for (unsigned i = 0; i < n; ++i) {
                Rgb v = i < cols.size() ? cols[i] : Rgb{};
                c_->SetColor(start + i, ToRGBColor(v.r, v.g, v.b));
            }
        }
        c_->UpdateLEDs();
        return true;
    }

    void Close() override {}

private:
    // Where each LED of a zone sits in its frame: along a strip, on the zone's matrix, or in the middle.
    std::vector<LedPos> Layout(unsigned z, unsigned n) {
        std::vector<LedPos> leds(n);
        for (unsigned i = 0; i < n; ++i) leds[i] = {(i + 0.5f) / n, 0.5f, c_->GetLEDName(c_->GetZoneStartIndex(z) + i)};
        zone_type t = c_->GetZoneType(z);
        if (t == ZONE_TYPE_MATRIX || t == ZONE_TYPE_MATRIX_LOOP_X || t == ZONE_TYPE_MATRIX_LOOP_Y) {
            unsigned h = c_->GetZoneMatrixMapHeight(z), w = c_->GetZoneMatrixMapWidth(z);
            const unsigned* map = c_->GetZoneMatrixMapData(z);
            if (map && h && w)
                for (unsigned y = 0; y < h; ++y)
                    for (unsigned x = 0; x < w; ++x) {
                        unsigned i = map[y * w + x];
                        if (i < n) {
                            leds[i].u = (x + 0.5f) / w;
                            leds[i].v = (y + 0.5f) / h;
                        }
                    }
        } else if (t == ZONE_TYPE_SINGLE && n == 1) {
            leds[0].u = leds[0].v = 0.5f;
        }
        return leds;
    }

    MapRect DefaultRect(unsigned z, unsigned n, Placer& place) {
        zone_type t = c_->GetZoneType(z);
        if (t == ZONE_TYPE_MATRIX || t == ZONE_TYPE_MATRIX_LOOP_X || t == ZONE_TYPE_MATRIX_LOOP_Y) {
            float w = (float)std::max(1u, c_->GetZoneMatrixMapWidth(z)), h = (float)std::max(1u, c_->GetZoneMatrixMapHeight(z));
            float k = std::min(6.f, std::min(140.f / w, 80.f / h));
            return place.Next(std::max(20.f, w * k), std::max(10.f, h * k));
        }
        if (n == 1) return place.Next(16, 16);
        return place.Next(std::clamp(n * 6.f, 30.f, 140.f), 10);
    }

    RGBController* c_;
    std::vector<unsigned> zones_;
    std::vector<Module> modules_;
};

}  // namespace

void OpenRgbDetect(const OpenRgbOptions& o, std::function<void()> done) {
    {
        std::lock_guard<std::mutex> l(gLock);
        if (gStarted) return;
        gStarted = true;
    }
    std::vector<std::pair<unsigned short, int>> ignore;
    for (auto& [vid, pid] : o.hidIgnore) ignore.push_back({vid, pid});
    OpenRgbSetHidIgnore(ignore);
    std::thread([o, done]() {
        // OpenRGB keeps its settings under %APPDATA%\OpenRGB; for RGBoris they go to its own data folder instead.
        const wchar_t* old = _wgetenv(L"APPDATA");
        std::wstring keep = old ? old : L"";
        // configDir ends in \OpenRGB, so OpenRGB's own choice already lands there.
        filesystem::path parent = filesystem::path(o.configDir).parent_path();
        std::error_code ec;
        filesystem::create_directories(o.configDir, ec);
        _wputenv_s(L"APPDATA", parent.wstring().c_str());
        ResourceManager* rm = ResourceManager::get();
        _wputenv_s(L"APPDATA", keep.c_str());
        rm->SetConfigurationDirectory(filesystem::path(o.configDir));

        // Every detector on: RGBoris has no switches for them, and a state OpenRGB kept from an older RGBoris must not
        // hide a device.
        SettingsManager* sm = rm->GetSettingsManager();
        json det = sm->GetSettings("Detectors");
        if (det.is_object() && det.contains("detectors")) {
            det.erase("detectors");
            sm->SetSettings("Detectors", det);
            sm->SaveSettings();
        }

        rm->Initialize(false, true, false, false, false);
        DetectionManager::get()->WaitForDetection();
        {
            std::lock_guard<std::mutex> l(gLock);
            DetectionManager::get()->LockRGBControllers();
            gFound = DetectionManager::get()->GetRGBControllers();
            DetectionManager::get()->UnlockRGBControllers();
            // A strip header whose length nobody has set (OpenRGB asks its user) gets 60 LEDs, as RGBoris's own
            // ARGB headers: the frame is cropped to the LEDs that are really there.
            for (RGBController* c : gFound)
                for (unsigned z = 0; c && z < c->GetZoneCount(); ++z)
                    if ((c->GetZoneFlags(z) & ZONE_FLAG_MANUALLY_CONFIGURABLE_SIZE) && c->GetLEDsInZone(z) == 0) {
                        unsigned lo = c->GetZoneLEDsMin(z), hi = c->GetZoneLEDsMax(z);
                        c->ResizeZone((int)z, (int)std::clamp(60u, lo, std::max(lo, hi)));
                    }
        }
        if (done) done();
    }).detach();
}

std::vector<std::unique_ptr<Device>> OpenRgbTakeDevices() {
    std::vector<std::unique_ptr<Device>> out;
    std::lock_guard<std::mutex> l(gLock);
    Placer place;
    for (RGBController* c : gFound) {
        if (!c || c->GetHidden()) continue;
        auto d = std::make_unique<OpenRgbDevice>(c, place);
        if (!d->Empty()) out.push_back(std::move(d));
    }
    gFound.clear();
    return out;
}

void OpenRgbShutdown() {
    std::lock_guard<std::mutex> l(gLock);
    if (gStarted) DetectionManager::get()->Cleanup();
}
