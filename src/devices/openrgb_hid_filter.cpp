// OpenRGB is built with hid_enumerate renamed to rgboris_hid_enumerate (cmake/openrgb/CMakeLists.txt): every HID list it
// asks for comes here first, and devices RGBoris must leave alone are taken out of it. So OpenRGB never opens them,
// whichever of its detectors would match (Logitech devices owned by G HUB, the devices RGBoris drives itself).
#undef hid_enumerate
#include <hidapi.h>

#include <mutex>
#include <utility>
#include <vector>

namespace {
std::mutex gLock;
std::vector<std::pair<unsigned short, int>> gIgnore;  // vendor, product (-1 = any)

bool Ignored(const hid_device_info* d) {
    for (auto& [vid, pid] : gIgnore)
        if (d->vendor_id == vid && (pid < 0 || d->product_id == pid)) return true;
    return false;
}
}  // namespace

void OpenRgbSetHidIgnore(const std::vector<std::pair<unsigned short, int>>& ignore) {
    std::lock_guard<std::mutex> l(gLock);
    gIgnore = ignore;
}

extern "C" struct hid_device_info* rgboris_hid_enumerate(unsigned short vendor_id, unsigned short product_id) {
    hid_device_info* all = hid_enumerate(vendor_id, product_id);
    std::lock_guard<std::mutex> l(gLock);
    hid_device_info *keep = nullptr, **keepTail = &keep, *drop = nullptr;
    for (hid_device_info* d = all; d;) {
        hid_device_info* next = d->next;
        d->next = nullptr;
        if (Ignored(d)) {
            d->next = drop;
            drop = d;
        } else {
            *keepTail = d;
            keepTail = &d->next;
        }
        d = next;
    }
    if (drop) hid_free_enumeration(drop);
    return keep;
}
