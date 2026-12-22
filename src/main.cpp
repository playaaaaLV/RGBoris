// RGBoris: SignalRGB-style lighting from an HTML map. The map page is rendered off-screen in WebView2,
// captured every frame, and each module frame drawn over it is sampled at its LED positions.
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <timeapi.h>
#include <wincodec.h>
#include <wincrypt.h>
#include <wrl.h>

#include <algorithm>
#include <atomic>
#include <thread>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "WebView2.h"
#include "WebView2EnvironmentOptions.h"
#include "devices/device.h"
#include "devices/openrgb_bridge.h"
#include "devices/plugin_driver.h"
#include "elevation.h"
#include "json.h"
#include "resource.h"
#include "runner.h"
#include "sampling.h"
#include "screen_mirror.h"
#include "util.h"
#include "win11_caption.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;

namespace {

// One RGBoris runs at a time: a start finds the running one by its window class (or its mutex while it is
// still starting), opens its window and quits.
// --no-elevate starts a test copy for development instead: own class and mutex, so it works next to the real
// instance, but it never touches the hardware and has no tray icon. The real instance stays the only one.
const wchar_t* kMainClass = L"RGBorisMain";
const wchar_t* kInstanceMutex = L"Local\\RGBoris.Instance";
bool gTestCopy = false;
constexpr wchar_t kSamplerClass[] = L"RGBorisSampler";
constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT WM_SHOW_MAIN = WM_APP + 2;
constexpr UINT WM_TICK = WM_APP + 4;
constexpr UINT WM_OPENRGB = WM_APP + 5;  // OpenRGB has finished looking for devices
constexpr UINT WM_CHOOSE_MAP = WM_APP + 6;  // the file dialog, opened outside the WebView2 callback that asked for it
constexpr UINT_PTR kTimerSlow = 2;
constexpr UINT_PTR kTimerReveal = 3;
constexpr UINT kMenuOpen = 100, kMenuAutostart = 101, kMenuExit = 102;
constexpr COLORREF kBackground = RGB(13, 15, 21);  // ui/style.css --bg
constexpr COLORREF kForeground = RGB(236, 238, 246);
constexpr int kMinWidthDip = 900, kMinHeightDip = 580;
constexpr int kArtworkInsetDip = 14;  // + 2 px transparent margin in res/caption.png = 16 px to the glyph

struct Preset {
    std::string name;
    std::string map;  // relative to Documents\RGBoris or absolute
    std::map<std::string, MapRect> rects;
    double speed = 1;                                 // of an animated map, 0.25-4
    json::Value colors = json::Value::MakeObject();  // the map's colours the user changed: {zone: {role: "#rrggbb"}}
};

struct Settings {
    std::string lastPreset = "Default";
    int fps = 30;
    int brightness = 100;
    int captureScale = 2;
    bool jpeg = false;  // capture format; PNG is exact, JPEG is cheaper to encode
    RECT window{};  // normal (restored) bounds, empty = default
    bool maximized = false;
    std::map<std::string, std::string> names;  // module id -> name given by the user
    std::set<std::string> disabled;            // modules switched off: dark, no frame on the map
    std::set<std::string> installed;           // bundled maps/presets copied once, so deleted ones stay deleted
};

struct App {
    HINSTANCE inst = nullptr;
    HWND main = nullptr;
    HWND sampler = nullptr;
    UINT taskbarCreated = 0;
    NOTIFYICONDATAW nid{};
    win11::Caption caption;
    HBRUSH background = nullptr;
    bool revealing = false;  // shown under DWM cloak until the UI has painted
    ComPtr<IWICBitmapSource> artwork;  // res/caption.png, premultiplied, 4x the 100% size
    HBITMAP artBitmap = nullptr;
    int artW = 0, artH = 0;
    UINT artDpi = 0;

    ComPtr<ICoreWebView2Environment> env;
    ComPtr<ICoreWebView2Controller> uiCtl, mapCtl;
    ComPtr<ICoreWebView2> ui, map;
    ComPtr<IWICImagingFactory> wic;
    bool uiReady = false;
    std::vector<std::pair<uint16_t, int>> driverHidIds;  // USB devices the driver DLLs drive: OpenRGB leaves them alone
    int presenceTicks = 0;
    bool uiVisible = false;

    Settings settings;
    fs::path presetsDir, mapsDir;
    std::vector<std::unique_ptr<DeviceRunner>> runners;
    std::vector<const Module*> modules;

    Preset preset;
    bool dirty = false;
    std::map<std::string, std::vector<std::pair<float, float>>> points;

    fs::path mapFile;
    fs::file_time_type mapTime{};
    bool screen = false;  // the map mirrors the screen instead of rendering itself (Ambient)
    json::Value mapInfo;  // what the map lets the user set (see CleanMapInfo), null until it says
    bool mapPending = false;  // the map is loading: it may still say what can be set
    std::wstring mapTag;      // "?v=<mtime>" of the map being loaded, to know its load from an older one's
    int capW = 640, capH = 400;
    int frameCount = 0;
    ULONGLONG fpsStart = 0;
    double fps = 0;
    int inFlight = 0;
    int captureGen = 0;  // goes up when the captures in flight are given up: their answers no longer count
    int webEpoch = 0;    // goes up with every WebView2 started: what an older one still answers is ignored
    std::wstring webArgs;  // the extra browser arguments of this start, for starting WebView2 again
    bool webStarted = false;  // WebView2 has run once: a later failure is retried quietly
    std::atomic<bool> tickPending{false};
    uint64_t captureSeq = 0, doneSeq = 0;
    LONGLONG nextDueQpc = 0;
    double latSum = 0, procSum = 0;
    int statN = 0;
    ULONGLONG statStart = 0;
    bool suspended = false;
    std::string lastStatus;
} g;

// ---------- helpers ----------

// Base64 of `size` bytes, added to the end of `out`.
void AppendBase64(std::string& out, const void* bin, size_t size) {
    const DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    DWORD len = 0;  // with the ending null
    if (!size || !CryptBinaryToStringA((const BYTE*)bin, (DWORD)size, flags, nullptr, &len)) return;
    size_t at = out.size();
    out.resize(at + len);
    if (!CryptBinaryToStringA((const BYTE*)bin, (DWORD)size, flags, out.data() + at, &len)) len = 0;
    out.resize(at + len);  // now without it
    while (out.size() > at && out.back() == '\0') out.pop_back();
}

std::wstring UrlEncode(const std::wstring& s) {
    std::string u = Narrow(s), out;
    for (unsigned char c : u) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += (char)c;
        else {
            char b[4];
            snprintf(b, sizeof b, "%%%02X", c);
            out += b;
        }
    }
    return Widen(out);
}

bool ValidName(const std::string& n) {
    if (n.empty() || n.size() > 80) return false;
    for (char c : n)
        if (strchr("\\/:*?\"<>|", c) || (unsigned char)c < 0x20) return false;
    return n != "." && n != "..";
}

fs::path ResolveMap(const std::string& stored) {
    if (stored.empty()) return {};
    fs::path p = Widen(stored);
    return p.is_absolute() ? p : DocumentsDir() / p;
}

std::string StoreMap(const fs::path& abs) {
    std::error_code ec;
    fs::path rel = fs::relative(abs, DocumentsDir(), ec);
    if (!ec && !rel.empty() && rel.native().rfind(L"..", 0) != 0) return Narrow(rel.generic_wstring());
    return Narrow(abs.wstring());
}

// ---------- settings & presets ----------

// A test copy keeps its own settings (test\settings.json), as its own maps and presets (test\Documents): the tests
// rename modules, switch them off, change the brightness and save and delete presets.
fs::path SettingsFile() { return (gTestCopy ? DataDir() / L"test" : DataDir()) / L"settings.json"; }

void LoadSettings() {
    std::string text;
    json::Value v;
    if (ReadFileBytes(SettingsFile(), text)) {
        bool ok = false;
        v = json::Parse(text, &ok);
        if (!ok) {  // keep the broken file for the user instead of silently replacing it
            std::error_code ec;
            fs::path bad = SettingsFile();
            bad += L".bad";
            fs::rename(SettingsFile(), bad, ec);
            Log("settings.json is not valid JSON, moved to settings.json.bad");
        }
    }
    auto& s = g.settings;
    s.lastPreset = v["lastPreset"].AsString(s.lastPreset);
    s.fps = std::clamp(v["fps"].AsInt(s.fps), 5, 60);
    s.brightness = std::clamp(v["brightness"].AsInt(s.brightness), 0, 100);
    s.captureScale = std::clamp(v["captureScale"].AsInt(s.captureScale), 1, 4);
    s.jpeg = v["captureFormat"].AsString("png") == "jpeg";
    const auto& w = v["window"];
    if (w.IsObject()) {
        int x = w["x"].AsInt(), y = w["y"].AsInt(), cx = w["w"].AsInt(), cy = w["h"].AsInt();
        if (cx > 0 && cy > 0) s.window = {x, y, x + cx, y + cy};
        s.maximized = w["maximized"].AsBool();
    }
    for (auto& kv : v["names"].AsObject())
        if (kv.second.IsString() && !kv.second.AsString().empty()) s.names[kv.first] = kv.second.AsString();
    for (auto& id : v["disabled"].AsArray())
        if (id.IsString()) s.disabled.insert(id.AsString());
    for (auto& f : v["installed"].AsArray())
        if (f.IsString()) s.installed.insert(f.AsString());

}

void SaveSettings() {
    auto& s = g.settings;
    json::Value v;
    v["lastPreset"] = s.lastPreset;
    v["fps"] = s.fps;
    v["brightness"] = s.brightness;
    v["captureScale"] = s.captureScale;
    v["captureFormat"] = s.jpeg ? "jpeg" : "png";
    if (!IsRectEmpty(&s.window)) {
        json::Value w;
        w["x"] = (int)s.window.left;
        w["y"] = (int)s.window.top;
        w["w"] = (int)(s.window.right - s.window.left);
        w["h"] = (int)(s.window.bottom - s.window.top);
        w["maximized"] = s.maximized;
        v["window"] = w;
    }
    if (!s.names.empty()) {
        json::Value n = json::Value::MakeObject();
        for (auto& kv : s.names) n[kv.first] = kv.second;
        v["names"] = n;
    }
    if (!s.disabled.empty()) {
        json::Value d = json::Value::MakeArray();
        for (auto& id : s.disabled) d.Push(id);
        v["disabled"] = d;
    }
    json::Value inst = json::Value::MakeArray();
    for (auto& f : s.installed) inst.Push(f);
    v["installed"] = inst;

    WriteFileBytes(SettingsFile(), json::Dump(v, true));
}

// The preset files by name, each with what tells a changed file from the one read before.
struct PresetFile {
    std::string name;
    fs::file_time_type time{};
    uintmax_t size = 0;
};

std::vector<PresetFile> ListPresetFiles() {
    std::vector<PresetFile> files;
    std::error_code ec;
    for (fs::directory_iterator it(g.presetsDir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e;
        if (!it->is_regular_file(e) || it->path().extension() != L".json") continue;
        PresetFile f;
        f.name = Narrow(it->path().stem().wstring());
        f.time = it->last_write_time(e);
        f.size = it->file_size(e);
        files.push_back(std::move(f));
    }
    std::sort(files.begin(), files.end(), [](const PresetFile& a, const PresetFile& b) { return a.name < b.name; });
    return files;
}

std::vector<std::string> ListPresets() {
    std::vector<std::string> names;
    for (auto& f : ListPresetFiles()) names.push_back(f.name);
    return names;
}

json::Value RectToJson(const MapRect& r) {
    auto round1 = [](float f) { return std::round(f * 10.f) / 10.f; };
    json::Value v;
    v["x"] = round1(r.x);
    v["y"] = round1(r.y);
    v["w"] = round1(r.w);
    v["h"] = round1(r.h);
    v["rot"] = round1(r.rot);
    if (r.Cropped()) {
        json::Value c = json::Value::MakeArray();
        for (float f : {r.cropL, r.cropT, r.cropR, r.cropB}) c.Push(std::round(f * 10000.f) / 10000.f);
        v["crop"] = c;
    }
    return v;
}

// A turned frame may be longer than the map's side: sizes go up to the diagonal.
const float kMapDiagonal = std::hypot(kMapW, kMapH);
constexpr float kMinCrop = 0.001f;  // smallest kept share of a side

MapRect RectFromJson(const json::Value& v, const MapRect& def) {
    MapRect r;
    r.w = std::clamp((float)v["w"].AsNumber(def.w), 1.f, kMapDiagonal);
    r.h = std::clamp((float)v["h"].AsNumber(def.h), 1.f, kMapDiagonal);
    r.x = std::clamp((float)v["x"].AsNumber(def.x), -r.w, kMapW);
    r.y = std::clamp((float)v["y"].AsNumber(def.y), -r.h, kMapH);
    float rot = std::fmod((float)v["rot"].AsNumber(def.rot), 360.f);
    r.rot = rot < 0 ? rot + 360.f : rot;
    const auto& c = v["crop"].AsArray();
    if (c.size() == 4) {
        r.cropL = std::clamp((float)c[0].AsNumber(0), 0.f, 1.f - kMinCrop);
        r.cropT = std::clamp((float)c[1].AsNumber(0), 0.f, 1.f - kMinCrop);
        r.cropR = std::clamp((float)c[2].AsNumber(1), r.cropL + kMinCrop, 1.f);
        r.cropB = std::clamp((float)c[3].AsNumber(1), r.cropT + kMinCrop, 1.f);
    }
    return r;
}

// Presets before version 2 stored a 90/270 degree frame as its turned outline: width and height swapped.
void UpgradeRect(MapRect& r) {
    if (std::lround(r.rot) % 180 != 90) return;
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    std::swap(r.w, r.h);
    r.x = cx - r.w / 2;
    r.y = cy - r.h / 2;
}

const Module* FindModule(const std::string& id) {
    for (auto* m : g.modules)
        if (m->id == id) return m;
    return nullptr;
}

std::string ModuleName(const Module* m) {
    auto it = g.settings.names.find(m->id);
    return it != g.settings.names.end() ? it->second : m->name;
}

json::Value NamesJson() {
    json::Value v;
    v["type"] = "names";
    json::Value n = json::Value::MakeObject();
    for (auto* m : g.modules) n[m->id] = ModuleName(m);
    v["names"] = n;
    return v;
}

// Empty or the hardware name itself: back to the hardware name.
void RenameModule(const std::string& id, const std::string& name) {
    const Module* m = FindModule(id);
    if (!m) return;
    std::wstring w = Widen(name);
    w.erase(std::remove_if(w.begin(), w.end(), [](wchar_t c) { return c < 0x20; }), w.end());
    size_t a = w.find_first_not_of(L" \t"), b = w.find_last_not_of(L" \t");
    w = a == std::wstring::npos ? L"" : w.substr(a, std::min<size_t>(b - a + 1, 60));
    std::string n = Narrow(w);
    if (n.empty() || n == m->name) g.settings.names.erase(id);
    else g.settings.names[id] = n;
    SaveSettings();
}

constexpr int kPresetVersion = 2;

// ---------- map settings: speed and colours ----------

bool IsHexColor(const std::string& s) {
    return s.size() == 7 && s[0] == '#' && std::all_of(s.begin() + 1, s.end(), [](char c) { return isxdigit((unsigned char)c) != 0; });
}

std::string Lower(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

bool ValidRole(const std::string& r) {
    return !r.empty() && r.size() <= 24 && std::none_of(r.begin(), r.end(), [](char c) { return (unsigned char)c < 0x20; });
}

double CleanSpeed(double s) { return std::clamp(std::round(s * 100) / 100, 0.25, 4.0); }

// Colours a zone may have: a few for a show (up to 5 by its design), one a LED for a still map (Static).
const size_t kMaxColours = 24;
const size_t kMaxZones = 24;

// A map's zone id: letters, digits, '-' and '_'.
bool ValidZoneId(const std::string& id) {
    return !id.empty() && id.size() <= 32 &&
           std::all_of(id.begin(), id.end(), [](char c) { return isalnum((unsigned char)c) || c == '-' || c == '_'; });
}

// The colours a preset keeps: {zone: {role: "#rrggbb"}}, at most kMaxColours a zone. The zones are the map's.
json::Value CleanColors(const json::Value& v) {
    json::Value out = json::Value::MakeObject();
    size_t zones = 0;
    for (auto& [id, roles] : v.AsObject()) {
        if (!ValidZoneId(id) || zones >= kMaxZones) continue;
        json::Value r = json::Value::MakeObject();
        int n = 0;
        for (auto& [role, c] : roles.AsObject())
            if (ValidRole(role) && IsHexColor(c.AsString()) && n++ < kMaxColours) r[role] = Lower(c.AsString());
        if (!r.AsObject().empty()) {
            out[id] = r;
            ++zones;
        }
    }
    return out;
}

// What a map lets the user set, as it tells (MAP_FORMAT.md): {animated, zones: [{id, name, area: [x, y, w, h],
// colors: [[role, "#rrggbb"], ...], cells: {role: [x, y, w, h]}}]}. Zones are parts of the map, whatever devices are
// placed there; a zone with a broken colour list is left out.
json::Value CleanMapInfo(const json::Value& m) {
    json::Value info;
    info["animated"] = m["animated"].AsBool(false);
    json::Value zones = json::Value::MakeArray();
    std::set<std::string> ids;
    for (auto& zone : m["zones"].AsArray()) {
        std::string id = zone["id"].AsString();
        const auto& list = zone["colors"].AsArray();
        if (!ValidZoneId(id) || !ids.insert(id).second || list.empty() || list.size() > kMaxColours) continue;
        json::Value cols = json::Value::MakeArray();
        std::set<std::string> seen;
        bool ok = true;
        for (auto& e : list) {
            const auto& a = e.AsArray();
            if (a.size() != 2 || !ValidRole(a[0].AsString()) || !IsHexColor(a[1].AsString()) || !seen.insert(a[0].AsString()).second) {
                ok = false;
                break;
            }
            json::Value pair = json::Value::MakeArray();
            pair.Push(a[0].AsString());
            pair.Push(Lower(a[1].AsString()));
            cols.Push(pair);
        }
        if (!ok) continue;
        json::Value z;
        z["id"] = id;
        std::string name = zone["name"].AsString();
        z["name"] = ValidRole(name) ? name : id;
        z["colors"] = cols;
        auto inMap = [](double ax, double ay, double aw, double ah) {
            return ax >= 0 && ay >= 0 && aw > 0 && ah > 0 && ax + aw <= kMapW + 0.5 && ay + ah <= kMapH + 0.5;
        };
        // Where the zone is [x, y, w, h] in map pixels; the whole map when the map does not say.
        json::Value r = json::Value::MakeArray();
        const auto& a = zone["area"].AsArray();
        double x = 0, y = 0, w = kMapW, h = kMapH;
        if (a.size() == 4) {
            double ax = a[0].AsNumber(-1), ay = a[1].AsNumber(-1), aw = a[2].AsNumber(0), ah = a[3].AsNumber(0);
            if (inMap(ax, ay, aw, ah)) {
                x = ax; y = ay; w = aw; h = ah;
            }
        }
        for (double q : {x, y, w, h}) r.Push(q);
        z["area"] = r;
        // Where each colour's own cell is [x, y, w, h], for a map with a colour a cell.
        json::Value cells = json::Value::MakeObject();
        for (auto& [role, c] : zone["cells"].AsObject()) {
            const auto& a4 = c.AsArray();
            if (!seen.count(role) || a4.size() != 4) continue;
            double cx = a4[0].AsNumber(-1), cy = a4[1].AsNumber(-1), cw = a4[2].AsNumber(0), ch = a4[3].AsNumber(0);
            if (!inMap(cx, cy, cw, ch)) continue;
            json::Value q = json::Value::MakeArray();
            for (double v : {cx, cy, cw, ch}) q.Push(v);
            cells[role] = q;
        }
        if (!cells.AsObject().empty()) z["cells"] = cells;
        zones.Push(z);
        if (zones.AsArray().size() >= kMaxZones) break;
    }
    info["palette"] = zones;
    return info;
}

json::Value PresetToJson(const Preset& p) {
    json::Value v;
    v["version"] = kPresetVersion;
    v["map"] = p.map;
    json::Value mods = json::Value::MakeObject();
    for (auto* m : g.modules) {
        auto it = p.rects.find(m->id);
        mods[m->id] = RectToJson(it != p.rects.end() ? it->second : m->defaultRect);
    }
    // Frames of devices not here now (switched off, unplugged) stay in the preset.
    for (auto& [id, r] : p.rects)
        if (!mods.Has(id)) mods[id] = RectToJson(r);
    v["modules"] = mods;
    if (std::abs(p.speed - 1) > 1e-6) v["speed"] = p.speed;
    if (!p.colors.AsObject().empty()) v["colors"] = p.colors;
    return v;
}

bool LoadPresetFile(const std::string& name, Preset& out) {
    std::string text;
    if (!ValidName(name) || !ReadFileBytes(g.presetsDir / (Widen(name) + L".json"), text)) return false;
    bool ok = false;
    json::Value v = json::Parse(text, &ok);
    if (!ok) return false;
    out = Preset{};
    out.name = name;
    out.map = v["map"].AsString();
    bool old = v["version"].AsInt(1) < kPresetVersion;
    for (auto& kv : v["modules"].AsObject()) {
        const Module* m = FindModule(kv.first);
        MapRect r = RectFromJson(kv.second, m ? m->defaultRect : MapRect{});
        if (old) UpgradeRect(r);
        out.rects[kv.first] = r;
    }
    out.speed = CleanSpeed(v["speed"].AsNumber(1));
    out.colors = CleanColors(v["colors"]);
    return true;
}

// What PresetStateJson has read from each preset file: a file is read again only when it has changed.
struct PresetSeen {
    fs::file_time_type time{};
    uintmax_t size = 0;
    std::string map;
};
std::map<std::string, PresetSeen> gPresetSeen;

bool SavePresetFile(const Preset& p) {
    gPresetSeen.erase(p.name);  // two saves one after the other can leave the same time and size
    return ValidName(p.name) && WriteFileBytes(g.presetsDir / (Widen(p.name) + L".json"), json::Dump(PresetToJson(p), true));
}

// First run: copy the bundled example maps and presets to Documents\RGBoris.
void InstallBundledContent() {
    std::error_code ec;
    fs::create_directories(g.presetsDir, ec);
    fs::create_directories(g.mapsDir, ec);
    auto copyDir = [&](const wchar_t* sub, const fs::path& to) {
        for (fs::directory_iterator it(ExeDir() / sub, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e;
            if (!it->is_regular_file(e)) continue;
            std::string key = Narrow(sub) + "/" + Narrow(it->path().filename().wstring());
            if (g.settings.installed.count(key)) continue;
            fs::path dst = to / it->path().filename();
            // Noted as copied only once it is there: a copy that failed is tried again at the next start.
            if (fs::exists(dst, e) || fs::copy_file(it->path(), dst, e)) g.settings.installed.insert(key);
        }
    };
    copyDir(L"maps", g.mapsDir);
    copyDir(L"presets", g.presetsDir);
}

// To the Recycle Bin, so a deleted preset can still be restored.
bool RecycleFile(const fs::path& p) {
    std::wstring from = p.wstring();
    from.push_back(L'\0');  // the list ends with two nulls
    SHFILEOPSTRUCTW op{};
    op.hwnd = g.main;
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

// ---------- LED geometry ----------

// Same turn as the UI's CSS rotate(): clockwise on screen, whose y axis points down.
// An LED cropped away gets NaN: it is not sampled and stays dark.
std::pair<float, float> LedToMap(const MapRect& r, float u, float v) {
    constexpr float e = 1e-4f;
    if (u < r.cropL - e || u > r.cropR + e || v < r.cropT - e || v > r.cropB + e) return {NAN, NAN};
    float s = (u - r.cropL) / (r.cropR - r.cropL), t = (v - r.cropT) / (r.cropB - r.cropT);
    float a = r.rot * 3.14159265f / 180.f, c = std::cos(a), sn = std::sin(a);
    float px = (s - 0.5f) * r.w, py = (t - 0.5f) * r.h;
    return {r.x + r.w / 2 + px * c - py * sn, r.y + r.h / 2 + px * sn + py * c};
}

MapRect RectFor(const Module& m) {
    auto it = g.preset.rects.find(m.id);
    return it != g.preset.rects.end() ? it->second : m.defaultRect;
}

// The part of the map a frame takes with its label (level, above the frame's outline or below it near the map's top,
// as wide as its name and its buttons; app.js renderFrames), at the stage's usual width of 800 px.
struct Footprint {
    float l, t, r, b;
    Footprint(const MapRect& q, const std::string& name) {
        float a = q.rot * 3.14159265f / 180.f, c = std::abs(std::cos(a)), s = std::abs(std::sin(a));
        float ex = (q.w * c + q.h * s) / 2, ey = (q.w * s + q.h * c) / 2, cx = q.x + q.w / 2, cy = q.y + q.h / 2;
        float u = kMapW / 800, left = cx - ex, tag = std::min(290.f, Widen(name).size() * 6.f + 62) * u;
        bool below = cy - ey < 14;
        l = left - 4 * u;
        t = cy - ey - (below ? 4 : 21) * u;
        r = std::max(cx + ex, left + tag) + 4 * u;
        b = cy + ey + (below ? 21 : 4) * u;
    }
    bool Hits(const Footprint& o) const { return l < o.r && o.l < r && t < o.b && o.t < b; }
};

// A module the preset has no place for (a device found after it was saved) gets the first spot from the top left
// where it covers no other frame or label; on a full map, its device's default place.
void PlaceNewModules() {
    std::vector<Footprint> taken;
    std::vector<const Module*> todo;
    for (auto* m : g.modules) {
        auto it = g.preset.rects.find(m->id);
        if (it == g.preset.rects.end()) todo.push_back(m);
        else if (!g.settings.disabled.count(m->id)) taken.emplace_back(it->second, ModuleName(m));
    }
    for (auto* m : todo) {
        const std::string name = ModuleName(m);
        MapRect place = m->defaultRect;
        bool found = false;
        for (float y = 0; !found && y + place.h <= kMapH; y += 2)
            for (float x = 0; x + place.w <= kMapW; x += 2) {
                MapRect c = m->defaultRect;
                c.x = x;
                c.y = y;
                Footprint f(c, name);
                if (f.r > kMapW) continue;
                if (std::none_of(taken.begin(), taken.end(), [&](const Footprint& o) { return o.Hits(f); })) {
                    place = c;
                    found = true;
                    break;
                }
            }
        Log("Map: %s placed at %.0f,%.0f (%s)", m->id.c_str(), place.x, place.y, found ? "free spot" : "map full");
        g.preset.rects[m->id] = place;
        if (!g.settings.disabled.count(m->id)) taken.emplace_back(place, name);
    }
}

void RecomputePoints() {
    PlaceNewModules();
    g.points.clear();
    for (auto* m : g.modules) {
        MapRect r = RectFor(*m);
        auto& pts = g.points[m->id];
        for (auto& led : m->leds) pts.push_back(LedToMap(r, led.u, led.v));
    }
}

// ---------- UI messaging ----------

void PostToUi(const std::string& jsonText) {
    if (g.ui && g.uiReady) g.ui->PostWebMessageAsJson(Widen(jsonText).c_str());
}

// <meta name="rgboris" content="colours">: the map's colours can be set in the Map tab (its presets are marked).
bool MapHasColours(const fs::path& p) {
    static std::map<std::wstring, std::pair<fs::file_time_type, bool>> seen;
    std::error_code ec;
    auto t = fs::last_write_time(p, ec);
    if (p.empty() || ec) return false;
    auto it = seen.find(p.wstring());
    if (it != seen.end() && it->second.first == t) return it->second.second;
    std::string html;
    bool yes = ReadFileBytes(p, html) && html.find("name=\"rgboris\" content=\"colours\"") != std::string::npos;
    seen[p.wstring()] = {t, yes};
    return yes;
}

json::Value PresetStateJson() {
    json::Value v;
    v["type"] = "preset";
    v["name"] = g.preset.name;
    v["map"] = g.preset.map;
    fs::path mp = ResolveMap(g.preset.map);
    std::error_code ec;
    v["mapName"] = Narrow(mp.filename().wstring());
    v["mapMissing"] = !g.preset.map.empty() && !fs::exists(mp, ec);
    v["modules"] = PresetToJson(g.preset)["modules"];
    v["speed"] = g.preset.speed;
    v["colors"] = g.preset.colors;
    v["dirty"] = g.dirty;
    json::Value list = json::Value::MakeArray(), maps = json::Value::MakeObject(), colours = json::Value::MakeArray();
    // The list is sent after every change to the layout's state: a preset file is read again only when it has changed.
    for (auto& f : ListPresetFiles()) {
        const std::string& n = f.name;
        list.Push(n);
        auto it = gPresetSeen.find(n);
        if (it == gPresetSeen.end() || it->second.time != f.time || it->second.size != f.size) {
            Preset p;
            if (!LoadPresetFile(n, p)) {  // not readable just now, or not a preset: looked at again the next time
                if (it != gPresetSeen.end()) gPresetSeen.erase(it);
                continue;
            }
            it = gPresetSeen.insert_or_assign(n, PresetSeen{f.time, f.size, p.map}).first;
        }
        const std::string& map = it->second.map;
        maps[n] = Narrow(fs::path(Widen(map)).filename().wstring());
        if (MapHasColours(ResolveMap(n == g.preset.name ? g.preset.map : map))) colours.Push(n);
    }
    v["presets"] = list;
    v["presetMaps"] = maps;
    v["presetColours"] = colours;
    return v;
}

void SendPresetState() { PostToUi(json::Dump(PresetStateJson())); }

json::Value StatusJson() {
    json::Value mods = json::Value::MakeObject();
    for (auto& r : g.runners)
        for (auto& kv : r->present ? r->Status() : std::map<std::string, ModuleStatus>{}) {
            json::Value s;
            s["ok"] = gTestCopy || kv.second.ok;  // a test copy shows its modules as working: it drives none
            s["msg"] = gTestCopy ? std::string() : kv.second.message;
            mods[kv.first] = s;
        }
    return mods;
}

void SendInit() {
    json::Value v;
    v["type"] = "init";
    v["brightness"] = g.settings.brightness;
    v["mapW"] = kMapW;
    v["mapH"] = kMapH;
    json::Value mods = json::Value::MakeArray();
    for (auto* m : g.modules) {
        json::Value jm;
        jm["id"] = m->id;
        jm["name"] = ModuleName(m);
        jm["hardwareName"] = m->name;
        jm["on"] = !g.settings.disabled.count(m->id);
        json::Value leds = json::Value::MakeArray();
        for (auto& l : m->leds) {
            json::Value p = json::Value::MakeArray();
            p.Push(l.u);
            p.Push(l.v);
            p.Push(l.name);
            leds.Push(p);
        }
        jm["leds"] = leds;
        jm["def"] = RectToJson(m->defaultRect);
        mods.Push(jm);
    }
    v["modules"] = mods;
    v["status"] = StatusJson();
    v["preset"] = PresetStateJson();
    v["mapInfo"] = g.mapInfo;
    v["mapPending"] = g.mapPending;
    PostToUi(json::Dump(v));
}

void SendStatusIfChanged() {
    json::Value v;
    v["type"] = "status";
    v["modules"] = StatusJson();
    std::string s = json::Dump(v);
    if (s != g.lastStatus) {
        g.lastStatus = s;
        PostToUi(s);
    }
}

// ---------- map sampler ----------

// The speed and colours of the preset, to the map (rig.js and the Static map take them).
void SendMapParams() {
    if (!g.map) return;
    json::Value v;
    v["type"] = "params";
    v["speed"] = g.preset.speed;
    v["colors"] = g.preset.colors;
    g.map->PostWebMessageAsJson(Widen(json::Dump(v)).c_str());
}

void SendMapInfo() {
    json::Value v;
    v["type"] = "mapInfo";
    v["info"] = g.mapInfo;
    v["pending"] = g.mapPending;
    PostToUi(json::Dump(v));
}

void LoadMap() {
    if (!g.map) return;
    g.mapInfo = json::Value();  // until the new map says what can be set
    fs::path p = ResolveMap(g.preset.map);
    std::error_code ec;
    g.mapPending = !p.empty() && fs::exists(p, ec);
    g.mapTag.clear();
    SendMapInfo();
    if (!g.mapPending) {
        g.mapFile.clear();
        g.screen = false;
        mirror::Close();
        g.map->NavigateToString(L"<html><body style='margin:0;background:#000'></body></html>");
        return;
    }
    ComPtr<ICoreWebView2_3> m3;
    if (FAILED(g.map.As(&m3)) || !m3) {
        Log("Map: this WebView2 Runtime cannot show a folder as a site");
        g.mapPending = false;
        SendMapInfo();
        return;
    }
    m3->ClearVirtualHostNameToFolderMapping(L"map.rgboris");
    m3->SetVirtualHostNameToFolderMapping(L"map.rgboris", p.parent_path().c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
    g.mapFile = p;
    g.mapTime = fs::last_write_time(p, ec);
    // <meta name="rgboris" content="screen">: the LEDs take the colours of the screen instead of the page.
    std::string html;
    ReadFileBytes(p, html);
    g.screen = html.find("name=\"rgboris\" content=\"screen\"") != std::string::npos;
    if (!g.screen) mirror::Close();
    g.mapTag = L"?v=" + std::to_wstring(g.mapTime.time_since_epoch().count());
    std::wstring url = L"https://map.rgboris/" + UrlEncode(p.filename().wstring()) + g.mapTag;
    g.map->Navigate(url.c_str());
    Log("Map: %s%s", Narrow(p.wstring()).c_str(), g.screen ? " (screen mirror)" : "");
}

void CheckMapChanged() {
    if (g.mapFile.empty()) return;
    std::error_code ec;
    auto t = fs::last_write_time(g.mapFile, ec);
    if (!ec && t != g.mapTime) LoadMap();
}

void OnPixels(const Picture& pic, const void* image, size_t imageSize, const char* mime, LONGLONG q0);

void OnCaptured(IStream* stream, LONGLONG startQpc) {
    LARGE_INTEGER qf, q0;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&q0);
    g.latSum += (double)(q0.QuadPart - startQpc) * 1000.0 / qf.QuadPart;
    HGLOBAL hg = nullptr;
    ULARGE_INTEGER pos{};
    LARGE_INTEGER zero{};
    if (!g.wic || FAILED(stream->Seek(zero, STREAM_SEEK_CUR, &pos)) || FAILED(GetHGlobalFromStream(stream, &hg)) || !pos.QuadPart)
        return;
    // The picture is read where the stream keeps it, without a copy; unlocked after the decoder below has gone.
    const BYTE* image = (const BYTE*)GlobalLock(hg);
    if (!image) return;
    struct Unlock {
        HGLOBAL h;
        ~Unlock() { GlobalUnlock(h); }
    } unlock{hg};

    ComPtr<IWICStream> ws;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> bgra;
    if (FAILED(g.wic->CreateStream(&ws)) || FAILED(ws->InitializeFromMemory((BYTE*)image, (DWORD)pos.QuadPart)) ||
        FAILED(g.wic->CreateDecoderFromStream(ws.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)) || FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &bgra)))
        return;
    UINT w = 0, h = 0;
    bgra->GetSize(&w, &h);
    if (!w || !h) return;
    static std::vector<uint8_t> px;  // kept between frames: a megabyte is not allocated and cleared for each of them
    px.resize((size_t)w * h * 4);
    if (FAILED(bgra->CopyPixels(nullptr, w * 4, (UINT)px.size(), px.data()))) return;
    Picture pic;
    pic.px = px.data();
    pic.w = w;
    pic.h = h;
    OnPixels(pic, image, (size_t)pos.QuadPart, g.settings.jpeg ? "jpeg" : "png", q0.QuadPart);
}

// A small picture as PNG, for the preview in the window.
std::string EncodePng(const std::vector<uint8_t>& px, int w, int h) {
    ComPtr<IWICBitmap> bmp;
    ComPtr<IStream> st;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> fr;
    WICPixelFormatGUID f = GUID_WICPixelFormat24bppBGR;
    if (!g.wic) return {};
    if (FAILED(g.wic->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppBGR, w * 4, (UINT)px.size(), (BYTE*)px.data(), &bmp)) ||
        FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &st)) || FAILED(g.wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) ||
        FAILED(enc->Initialize(st.Get(), WICBitmapEncoderNoCache)) || FAILED(enc->CreateNewFrame(&fr, nullptr)) ||
        FAILED(fr->Initialize(nullptr)) || FAILED(fr->SetSize(w, h)) || FAILED(fr->SetPixelFormat(&f)) ||
        FAILED(fr->WriteSource(bmp.Get(), nullptr)) || FAILED(fr->Commit()) || FAILED(enc->Commit()))
        return {};
    HGLOBAL hg = nullptr;
    STATSTG stat{};
    std::string out;
    if (FAILED(GetHGlobalFromStream(st.Get(), &hg)) || FAILED(st->Stat(&stat, STATFLAG_NONAME))) return {};
    if (void* p = GlobalLock(hg)) {
        out.assign((const char*)p, (size_t)stat.cbSize.QuadPart);
        GlobalUnlock(hg);
    }
    return out;
}

// Ambient: the shrunken screen, spread over the map with blending between its pixels, so each LED takes the
// colour of the part of the screen under it and moves smoothly; the preview shows the small picture.
void CaptureScreen() {
    LARGE_INTEGER q0;
    QueryPerformanceCounter(&q0);
    static std::vector<uint8_t> tiny;  // kept between frames
    int w = 0, h = 0;
    if (!mirror::Grab(tiny, w, h)) {  // nothing yet: dark
        tiny.assign(4, 0);
        w = h = 1;
    }
    // The LEDs read the small picture as if it were spread over twice the map (sampling.h).
    Picture pic;
    pic.w = (unsigned)kMapW * 2;
    pic.h = (unsigned)kMapH * 2;
    pic.tiny = tiny.data();
    pic.tw = w;
    pic.th = h;
    std::string png = g.uiReady && g.uiVisible ? EncodePng(tiny, w, h) : std::string();
    OnPixels(pic, png.data(), png.size(), "png", q0.QuadPart);
}

void OnPixels(const Picture& pic, const void* image, size_t imageSize, const char* mime, LONGLONG q0Qpc) {
    LARGE_INTEGER qf, q1;
    QueryPerformanceFrequency(&qf);
    float sx = pic.w / kMapW, sy = pic.h / kMapH;
    int rad = (int)std::lround(sx / 2);  // 3x3 pixels at 2x capture = 1.5 map units
    float bright = g.settings.brightness / 100.f;
    // The window shows the picture and the colour of each LED; while it is hidden nothing is put together for it.
    const bool toUi = g.uiReady && g.uiVisible && imageSize;
    static const char kHex[] = "0123456789abcdef";
    static std::string leds, msg;  // kept between frames
    leds.assign("{");
    ColorFrame colors;
    for (auto& kv : g.points) {
        auto& out = colors[kv.first];
        if (g.settings.disabled.count(kv.first)) {
            out.assign(kv.second.size(), Rgb{});
            continue;
        }
        const auto& pts = kv.second;
        out.reserve(pts.size());
        if (toUi) {
            if (leds.size() > 1) leds += ',';
            leds += '"';
            leds += kv.first;
            leds += "\":\"";
        }
        for (const auto& pt : pts) {
            Rgb c{};  // cropped away (NaN): dark
            if (!std::isnan(pt.first)) c = SampleLed(pic, pt.first, pt.second, sx, sy, rad, bright);
            out.push_back(c);
            if (toUi)
                for (uint8_t v : {c.r, c.g, c.b}) {
                    leds += kHex[v >> 4];
                    leds += kHex[v & 15];
                }
        }
        if (toUi) leds += '"';
    }
    leds += '}';
    for (auto& r : g.runners) r->Submit(colors);

    QueryPerformanceCounter(&q1);
    g.procSum += (double)(q1.QuadPart - q0Qpc) * 1000.0 / qf.QuadPart;
    if (++g.statN >= 300) {
        Log("Capture: %.1f fps, latency %.1f ms, processing %.1f ms, png %zu bytes", g.fps, g.latSum / g.statN, g.procSum / g.statN, imageSize);
        g.statN = 0;
        g.latSum = g.procSum = 0;
    }
    ++g.frameCount;
    ULONGLONG now = GetTickCount64();
    if (now - g.fpsStart >= 1000) {
        g.fps = g.frameCount * 1000.0 / (now - g.fpsStart);
        g.frameCount = 0;
        g.fpsStart = now;
    }
    if (toUi) {
        char fpsText[32];
        snprintf(fpsText, sizeof fpsText, "%.1f", g.fps);
        msg.assign("{\"type\":\"frame\",\"fps\":");
        msg += fpsText;
        msg += ",\"mime\":\"";
        msg += mime;
        msg += "\",\"png\":\"";
        AppendBase64(msg, image, imageSize);
        msg += "\",\"leds\":";
        msg += leds;
        msg += '}';
        PostToUi(msg);
    }
}

// Up to two captures in flight: CapturePreview takes ~2 compositor frames, so one at a time caps us near 20 fps.
void TryCapture() {
    if (!g.map || g.suspended || g.inFlight >= 2) return;
    LARGE_INTEGER now, qf;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&qf);
    // Fixed cadence: the next start is due one interval after the previous due time, not after the actual start.
    LONGLONG interval = qf.QuadPart / g.settings.fps;
    if (now.QuadPart < g.nextDueQpc) return;
    g.nextDueQpc = std::max(g.nextDueQpc + interval, now.QuadPart - interval / 2);
    if (g.screen) {
        CaptureScreen();
        return;
    }
    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return;
    ++g.inFlight;
    uint64_t seq = ++g.captureSeq;
    LONGLONG start = now.QuadPart;
    int gen = g.captureGen;
    HRESULT hr = g.map->CapturePreview(g.settings.jpeg ? COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_JPEG : COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream.Get(),
                                       Callback<ICoreWebView2CapturePreviewCompletedHandler>([stream, seq, start, gen](HRESULT res) -> HRESULT {
                                           if (gen != g.captureGen) return S_OK;  // given up: its WebView2 has been replaced
                                           --g.inFlight;
                                           if (SUCCEEDED(res) && seq > g.doneSeq) {
                                               g.doneSeq = seq;
                                               OnCaptured(stream.Get(), start);
                                           }
                                           TryCapture();
                                           return S_OK;
                                       }).Get());
    if (FAILED(hr)) --g.inFlight;
}
// ---------- start-up without a UAC prompt ----------

bool HasArg(const wchar_t* cmdLine, const wchar_t* arg) { return wcsstr(cmdLine, arg) != nullptr; }

// The running instance may be elevated: wWinMain lets WM_SHOW_MAIN through its message filter.
void ShowInstance(HWND wnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(wnd, &pid);
    AllowSetForegroundWindow(pid);
    PostMessageW(wnd, WM_SHOW_MAIN, 0, 0);
}

// Waits for an instance that is starting from the task or the UAC prompt.
bool WaitForInstance(DWORD timeoutMs, bool show) {
    for (DWORD waited = 0; waited < timeoutMs; waited += 100) {
        if (HWND wnd = FindWindowW(kMainClass, nullptr)) {
            if (show) ShowInstance(wnd);
            return true;
        }
        Sleep(100);
    }
    return false;
}

// Without rights: start through the task (no prompt) or, until the task exists, through the UAC prompt.
// True when another process took over.
bool HandOverToElevated(bool show) {
    ElevationTask task = QueryElevationTask();
    if (task.exists && task.matchesExe && RunElevationTask() && WaitForInstance(10000, show)) return true;
    return RelaunchElevated(show ? L"--elevated --show" : L"--elevated");
}

// ---------- window & tray ----------

void UpdateUiVisibility() {
    bool vis = IsWindowVisible(g.main) && !IsIconic(g.main);
    if (vis == g.uiVisible) return;
    g.uiVisible = vis;
    if (g.uiCtl) g.uiCtl->put_IsVisible(vis);
}

int Dip(int v) { return MulDiv(v, GetDpiForWindow(g.main), 96); }

// Normal bounds and maximized state for the next start; minimizing and hiding keep the last values.
void RememberPlacement() {
    WINDOWPLACEMENT wp{sizeof wp};
    if (!IsWindowVisible(g.main) || !GetWindowPlacement(g.main, &wp)) return;
    bool maximized = IsIconic(g.main) ? (wp.flags & WPF_RESTORETOMAXIMIZED) != 0 : IsZoomed(g.main) != FALSE;
    auto& s = g.settings;
    if (EqualRect(&s.window, &wp.rcNormalPosition) && s.maximized == maximized) return;
    s.window = wp.rcNormalPosition;
    s.maximized = maximized;
    SaveSettings();
}

// Saved bounds when they are still on a monitor, else a centred default on the primary monitor.
void PlaceMain() {
    RECT r = g.settings.window;  // workspace coordinates, as GetWindowPlacement returned them
    if (!IsRectEmpty(&r)) {
        HMONITOR mon = MonitorFromRect(&r, MONITOR_DEFAULTTONULL);
        MONITORINFO mi{sizeof mi};
        RECT strip{r.left, r.top, r.right, r.top + 40}, hit;
        if (mon && GetMonitorInfoW(mon, &mi) && IntersectRect(&hit, &strip, &mi.rcMonitor) && hit.right - hit.left >= 120) {
            WINDOWPLACEMENT wp{sizeof wp};
            GetWindowPlacement(g.main, &wp);
            wp.rcNormalPosition = r;
            wp.showCmd = SW_HIDE;
            wp.flags = 0;
            SetWindowPlacement(g.main, &wp);
            return;
        }
    }
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    const RECT& work = mi.rcWork;
    int w = std::min<int>(Dip(1240), work.right - work.left);
    int h = std::min<int>(Dip(820), work.bottom - work.top);
    SetWindowPos(g.main, nullptr, work.left + (work.right - work.left - w) / 2, work.top + (work.bottom - work.top - h) / 2, w, h,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

// First frame without flashes: the window is shown under a DWM cloak and uncloaked once the UI reports
// a painted frame (or after a timeout, so a broken UI never leaves an invisible window).
void FinishReveal() {
    if (!g.revealing) return;
    g.revealing = false;
    KillTimer(g.main, kTimerReveal);
    GdiFlush();
    DwmFlush();
    BOOL off = FALSE;
    DwmSetWindowAttribute(g.main, DWMWA_CLOAK, &off, sizeof off);
    DwmSetWindowAttribute(g.main, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof off);
    SetForegroundWindow(g.main);
}

void ShowMain() {
    if (IsWindowVisible(g.main)) {
        if (IsIconic(g.main)) ShowWindow(g.main, SW_RESTORE);
        SetForegroundWindow(g.main);
        return;
    }
    if (g.revealing) return;
    BOOL on = TRUE;
    DwmSetWindowAttribute(g.main, DWMWA_TRANSITIONS_FORCEDISABLED, &on, sizeof on);
    DwmSetWindowAttribute(g.main, DWMWA_CLOAK, &on, sizeof on);
    g.revealing = true;
    SetTimer(g.main, kTimerReveal, 4000, nullptr);
    ShowWindow(g.main, g.settings.maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    UpdateUiVisibility();
    if (g.uiReady) PostToUi("{\"type\":\"reveal\"}");  // the UI answers "shown" after its next painted frame
}

void AddTrayIcon() {
    if (gTestCopy) return;
    g.nid.cbSize = sizeof g.nid;
    g.nid.hWnd = g.main;
    g.nid.uID = 1;
    g.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g.nid.uCallbackMessage = WM_TRAY;
    if (!g.nid.hIcon)  // once: the icon is added again each time Explorer starts anew
        g.nid.hIcon = (HICON)LoadImageW(g.inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                        GetSystemMetrics(SM_CYSMICON), 0);
    wcscpy_s(g.nid.szTip, L"RGBoris");
    Shell_NotifyIconW(NIM_ADD, &g.nid);
}

void ShowTrayMenu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, kMenuOpen, L"Open");
    bool autostart = QueryElevationTask().autostart;
    AppendMenuW(m, MF_STRING | (autostart ? MF_CHECKED : 0), kMenuAutostart, L"Start with Windows");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, kMenuExit, L"Exit");
    SetMenuDefaultItem(m, kMenuOpen, FALSE);
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g.main);
    UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g.main, nullptr);
    DestroyMenu(m);
    if (cmd == kMenuOpen) ShowMain();
    else if (cmd == kMenuAutostart) {
        if (!IsElevated() || !RegisterElevationTask(!autostart))
            MessageBoxW(g.main, L"Could not change autostart (administrator rights required).", L"RGBoris", MB_ICONWARNING);
    } else if (cmd == kMenuExit) DestroyWindow(g.main);
}

// The UI starts below the caption strip so it never covers the system buttons.
void ResizeUi() {
    if (!g.uiCtl) return;
    RECT rc;
    GetClientRect(g.main, &rc);
    rc.top = std::min<LONG>(win11::Caption::inset(g.main), rc.bottom);
    g.uiCtl->put_Bounds(rc);
}

// ---------- caption artwork ----------

void LoadArtwork() {
    HRSRC res = FindResourceW(g.inst, MAKEINTRESOURCEW(IDR_CAPTION), RT_RCDATA);
    HGLOBAL mem = res ? LoadResource(g.inst, res) : nullptr;
    if (!mem || !g.wic) return;
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream((const BYTE*)LockResource(mem), SizeofResource(g.inst, res)));
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> conv;
    if (!stream || FAILED(g.wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(g.wic->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        return;
    ComPtr<IWICBitmap> bitmap;  // decoded once; the resource stream is not needed afterwards
    if (SUCCEEDED(g.wic->CreateBitmapFromSource(conv.Get(), WICBitmapCacheOnLoad, &bitmap))) g.artwork = bitmap;
}

// The artwork scaled for the window's DPI as a premultiplied top-down DIB.
bool ArtworkBitmap() {
    UINT dpi = GetDpiForWindow(g.main);
    if (g.artBitmap && g.artDpi == dpi) return true;
    if (!g.artwork) return false;
    if (g.artBitmap) DeleteObject(g.artBitmap);
    g.artBitmap = nullptr;
    UINT sw = 0, sh = 0;
    g.artwork->GetSize(&sw, &sh);
    int w = std::max(1, MulDiv((int)sw, dpi, 96 * 4)), h = std::max(1, MulDiv((int)sh, dpi, 96 * 4));
    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(g.wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(g.artwork.Get(), w, h, WICBitmapInterpolationModeHighQualityCubic)))
        return false;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof bi.bmiHeader, w, -h, 1, 32, BI_RGB};
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) return false;
    if (FAILED(scaler->CopyPixels(nullptr, w * 4, w * h * 4, (BYTE*)bits))) {
        DeleteObject(bmp);
        return false;
    }
    g.artBitmap = bmp;
    g.artW = w;
    g.artH = h;
    g.artDpi = dpi;
    return true;
}

void PaintMain(HDC dc, const RECT& dirty) {
    FillRect(dc, &dirty, g.background);
    win11::Caption::clearGlass(g.main, dc);
    RECT art = win11::Caption::artwork(g.main);
    if (IsRectEmpty(&art) || !ArtworkBitmap()) return;
    // Same gap from the visible top edge as from the left edge; art.top is that edge in both window states.
    int x = art.left + Dip(kArtworkInsetDip), y = art.top + Dip(kArtworkInsetDip);
    if (x + g.artW > art.right) return;
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, g.artBitmap);
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    AlphaBlend(dc, x, y, g.artW, g.artH, mem, 0, 0, g.artW, g.artH, bf);
    SelectObject(mem, old);
    DeleteDC(mem);
}

// ---------- UI commands ----------

void ApplyPreset(Preset p) {
    g.preset = std::move(p);
    g.dirty = false;
    RecomputePoints();
    LoadMap();
    g.settings.lastPreset = g.preset.name;
    SaveSettings();
    SendPresetState();
}

// Called from the window's own message (WM_CHOOSE_MAP), never from a WebView2 callback: while such a callback
// has not returned, WebView2 delivers nothing else, and the map would stand still for as long as the dialog is open.
void ChooseMap() {
    static bool open = false;
    if (open) return;
    open = true;
    struct Done {
        ~Done() { open = false; }
    } done;
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return;
    COMDLG_FILTERSPEC filter[] = {{L"HTML map (*.html; *.htm)", L"*.html;*.htm"}};
    dlg->SetFileTypes(1, filter);
    dlg->SetTitle(L"Choose HTML map");
    ComPtr<IShellItem> folder;
    fs::path current = ResolveMap(g.preset.map);
    fs::path startDir = current.empty() ? g.mapsDir : current.parent_path();
    if (SUCCEEDED(SHCreateItemFromParsingName(startDir.c_str(), nullptr, IID_PPV_ARGS(&folder)))) dlg->SetFolder(folder.Get());
    if (dlg->Show(g.main) != S_OK) return;
    ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (FAILED(dlg->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return;
    g.preset.map = StoreMap(path);
    CoTaskMemFree(path);
    g.dirty = true;
    LoadMap();
    SendPresetState();
}

void SetMapFromDrop(const std::wstring& fileUri) {
    wchar_t path[MAX_PATH * 2];
    DWORD len = (DWORD)std::size(path);
    if (FAILED(PathCreateFromUrlW(fileUri.c_str(), path, &len, 0))) return;
    fs::path p = path;
    auto ext = p.extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
    if (ext != L".html" && ext != L".htm") return;
    g.preset.map = StoreMap(p);
    g.dirty = true;
    LoadMap();
    SendPresetState();
}

void OnUiMessage(const json::Value& msg) {
    std::string cmd = msg["cmd"].AsString();
    if (cmd == "init") {
        g.uiReady = true;
        g.lastStatus.clear();
        SendInit();
    } else if (cmd == "shown") {
        // Sent two animation frames after rendering; a capture of the UI completes only once such a frame
        // has reached the compositor, so the window is uncloaked with the UI already on it.
        ComPtr<IStream> stream;
        if (!g.revealing || !g.ui || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
            FAILED(g.ui->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_JPEG, stream.Get(),
                                        Callback<ICoreWebView2CapturePreviewCompletedHandler>([stream](HRESULT) -> HRESULT {
                                            FinishReveal();
                                            return S_OK;
                                        }).Get())))
            FinishReveal();
    } else if (cmd == "layout") {
        for (auto& kv : msg["modules"].AsObject()) {
            const Module* m = FindModule(kv.first);
            if (m) g.preset.rects[kv.first] = RectFromJson(kv.second, m->defaultRect);
        }
        RecomputePoints();
        // The Map tab: speed and colours, live on the map.
        bool params = false;
        if (msg.Has("speed")) {
            double s = CleanSpeed(msg["speed"].AsNumber(1));
            params = s != g.preset.speed;
            g.preset.speed = s;
        }
        if (msg.Has("colors")) {
            json::Value c = CleanColors(msg["colors"]);
            if (json::Dump(c) != json::Dump(g.preset.colors)) {
                g.preset.colors = c;
                params = true;
            }
        }
        if (params) SendMapParams();
        // The UI settles "unsaved" itself (undo can return to the saved state) and sends the map back on undo/redo.
        bool changed = false;
        if (msg["map"].IsString() && msg["map"].AsString() != g.preset.map) {
            g.preset.map = msg["map"].AsString();
            LoadMap();
            changed = true;
        }
        bool dirty = msg["dirty"].AsBool(true);
        if (dirty != g.dirty) {
            g.dirty = dirty;
            changed = true;
        }
        if (changed) SendPresetState();
    } else if (cmd == "save" || cmd == "saveAs") {
        Preset p = g.preset;
        if (cmd == "saveAs") p.name = msg["name"].AsString();
        if (!ValidName(p.name)) {
            PostToUi("{\"type\":\"error\",\"text\":\"Invalid preset name\"}");
            return;
        }
        if (!SavePresetFile(p)) {
            PostToUi("{\"type\":\"error\",\"text\":\"Could not save the preset\"}");
            return;
        }
        g.preset = p;
        g.dirty = false;
        g.settings.lastPreset = p.name;
        SaveSettings();
        SendPresetState();
    } else if (cmd == "delete") {
        std::string name = msg["name"].AsString();
        if (!ValidName(name) || !RecycleFile(g.presetsDir / (Widen(name) + L".json"))) {
            PostToUi("{\"type\":\"error\",\"text\":\"Could not delete the preset\"}");
            return;
        }
        if (name != g.preset.name) {
            SendPresetState();
            return;
        }
        // The next preset in the list takes its place; without any, the layout stays as unsaved.
        auto names = ListPresets();
        auto next = std::upper_bound(names.begin(), names.end(), name);
        if (next == names.end() && !names.empty()) --next;
        Preset p;
        if (next != names.end() && LoadPresetFile(*next, p)) ApplyPreset(std::move(p));
        else {
            g.dirty = true;
            SendPresetState();
        }
    } else if (cmd == "load") {
        Preset p;
        if (LoadPresetFile(msg["name"].AsString(), p)) ApplyPreset(std::move(p));
        else PostToUi("{\"type\":\"error\",\"text\":\"Could not load the preset\"}");
    } else if (cmd == "rename") {
        RenameModule(msg["id"].AsString(), msg["name"].AsString());
        PostToUi(json::Dump(NamesJson()));
    } else if (cmd == "enable") {
        std::string id = msg["id"].AsString();
        if (!FindModule(id)) return;
        if (msg["on"].AsBool(true)) g.settings.disabled.erase(id);
        else g.settings.disabled.insert(id);
        SaveSettings();
        json::Value v, off = json::Value::MakeArray();
        v["type"] = "disabled";
        for (auto& d : g.settings.disabled) off.Push(d);
        v["ids"] = off;
        PostToUi(json::Dump(v));
    } else if (cmd == "brightness") {
        // Overall brightness for every preset (Map tab): live while sliding, written to the settings when let go.
        g.settings.brightness = std::clamp(msg["value"].AsInt(g.settings.brightness), 0, 100);
        if (msg["save"].AsBool(false)) SaveSettings();
    } else if (cmd == "chooseMap") {
        PostMessageW(g.main, WM_CHOOSE_MAP, 0, 0);
    } else if (cmd == "reloadMap") {
        LoadMap();
    }
}

// ---------- WebView2 setup ----------

// Something to do again after a failure, a little later and less and less often while it keeps failing:
// after 0.7 s, twice after 5 s, then every 30 s; a failure more than a minute after the last try starts the count again.
struct Retry {
    ULONGLONG dueAt = 0, lastAt = 0;
    int failures = 0;
    void Schedule() {
        if (dueAt) return;  // already waiting
        ULONGLONG now = GetTickCount64();
        if (now > lastAt + 60000) failures = 0;
        dueAt = now + (failures == 0 ? 700 : failures < 3 ? 5000 : 30000);
        lastAt = dueAt;
        ++failures;
    }
    bool Due() {
        if (!dueAt || GetTickCount64() < dueAt) return false;
        dueAt = 0;
        return true;
    }
};
Retry gMapReload, gUiReload, gMapCreate, gUiCreate, gWebRestart;

// A WebView2 process has gone (crashed, was ended, ran out of memory). Without an answer the lights would stay as
// they were until RGBoris is started again: the page of a lost renderer is loaded again, and after the loss of the
// browser process itself the whole WebView2 is started again. Both from the slow timer, outside this callback.
HRESULT OnProcessFailed(bool map, ICoreWebView2ProcessFailedEventArgs* a) {
    COREWEBVIEW2_PROCESS_FAILED_KIND kind = COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED;
    a->get_ProcessFailedKind(&kind);
    Log("WebView2 (%s): process failed, kind %d", map ? "map" : "window", (int)kind);
    if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) gWebRestart.Schedule();
    else if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) (map ? gMapReload : gUiReload).Schedule();
    return S_OK;  // the other kinds (GPU, utility, a frame's renderer, not responding) WebView2 gets over by itself
}

void CreateWebViews(const std::wstring& extraArgs);
void CreateSampler();
void CreateUi();

// From the slow timer: what OnProcessFailed and a view that could not be made asked for.
void RecoverWebViews() {
    // A view that could not be made is made again by itself while the other one works: the lights do not stop for
    // the window, nor the window for the lights. With neither of them the whole WebView2 is started again.
    bool restart = gWebRestart.Due();
    if (gMapCreate.Due() && !g.map) {
        if (g.env && g.ui) CreateSampler();
        else restart = true;
    }
    if (gUiCreate.Due() && !g.ui) {
        if (g.env && g.map) CreateUi();
        else restart = true;
    }
    if (restart) {
        Log("WebView2: starting again");
        ++g.webEpoch;
        ++g.captureGen;  // the captures in flight will never be answered
        g.inFlight = 0;
        g.uiReady = false;
        gMapReload.dueAt = gUiReload.dueAt = gMapCreate.dueAt = gUiCreate.dueAt = gWebRestart.dueAt = 0;
        if (g.mapCtl) g.mapCtl->Close();
        if (g.uiCtl) g.uiCtl->Close();
        g.map.Reset();
        g.mapCtl.Reset();
        g.ui.Reset();
        g.uiCtl.Reset();
        g.env.Reset();
        CreateWebViews(g.webArgs);
        return;
    }
    if (gMapReload.Due() && g.map) {
        Log("WebView2 (map): loading the map again");
        ++g.captureGen;
        g.inFlight = 0;
        LoadMap();
    }
    if (gUiReload.Due() && g.ui) {
        Log("WebView2 (window): loading the window again");
        g.uiReady = false;
        g.ui->Navigate(L"https://app.rgboris/index.html");  // the page asks for everything again ("init")
    }
}

void CreateSampler() {
    int epoch = g.webEpoch;
    HRESULT asked = g.env->CreateCoreWebView2Controller(
        g.sampler, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([epoch](HRESULT hr, ICoreWebView2Controller* ctl) -> HRESULT {
            if (epoch != g.webEpoch) {  // of a WebView2 that has been replaced meanwhile
                if (ctl) ctl->Close();
                return S_OK;
            }
            if (FAILED(hr) || !ctl) {
                Log("Sampler controller failed: %08lX", hr);
                gMapCreate.Schedule();
                return S_OK;
            }
            g.mapCtl = ctl;
            if (FAILED(g.mapCtl->get_CoreWebView2(&g.map)) || !g.map) {
                Log("Sampler: no WebView2 in its controller");
                g.mapCtl->Close();
                g.mapCtl.Reset();
                gMapCreate.Schedule();
                return S_OK;
            }
            ComPtr<ICoreWebView2Controller3> c3;
            if (SUCCEEDED(g.mapCtl.As(&c3))) {
                c3->put_ShouldDetectMonitorScaleChanges(FALSE);
                c3->put_RasterizationScale(1.0);
            }
            ComPtr<ICoreWebView2Controller2> c2;
            if (SUCCEEDED(g.mapCtl.As(&c2))) c2->put_DefaultBackgroundColor({255, 0, 0, 0});
            RECT rc{0, 0, g.capW, g.capH};
            g.mapCtl->put_Bounds(rc);
            g.mapCtl->put_ZoomFactor((double)g.settings.captureScale);
            g.mapCtl->put_IsVisible(TRUE);

            ComPtr<ICoreWebView2Settings> s;
            if (SUCCEEDED(g.map->get_Settings(&s)) && s) {
                s->put_AreDevToolsEnabled(FALSE);
                s->put_AreDefaultContextMenusEnabled(FALSE);
                s->put_AreDefaultScriptDialogsEnabled(FALSE);
                s->put_IsStatusBarEnabled(FALSE);
                s->put_IsZoomControlEnabled(FALSE);
            }

            g.map->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
                                         [](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* a) -> HRESULT { return OnProcessFailed(true, a); }).Get(),
                                     nullptr);
            g.map->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                                              [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) -> HRESULT {
                                                  a->put_Handled(TRUE);
                                                  return S_OK;
                                              }).Get(),
                                          nullptr);
            // A map tells what can be set ({type: "map", animated, palette}) and gets the preset's settings back.
            g.map->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                              [](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* a) -> HRESULT {
                                                  LPWSTR text = nullptr;
                                                  if (SUCCEEDED(a->get_WebMessageAsJson(&text)) && text) {
                                                      bool ok = false;
                                                      json::Value v = json::Parse(Narrow(text), &ok);
                                                      if (ok && v["type"].AsString() == "map") {
                                                          g.mapInfo = CleanMapInfo(v);
                                                          g.mapPending = false;
                                                          SendMapInfo();
                                                          SendMapParams();
                                                      }
                                                  }
                                                  CoTaskMemFree(text);
                                                  return S_OK;
                                              }).Get(),
                                          nullptr);
            g.map->add_NavigationCompleted(
                Callback<ICoreWebView2NavigationCompletedEventHandler>([](ICoreWebView2* wv, ICoreWebView2NavigationCompletedEventArgs* a) -> HRESULT {
                    // Keep the CSS viewport at exactly 320 x 200 whatever the navigation did to the zoom.
                    if (g.mapCtl) g.mapCtl->put_ZoomFactor((double)g.settings.captureScale);
                    BOOL ok = FALSE;
                    a->get_IsSuccess(&ok);
                    LPWSTR src = nullptr;
                    wv->get_Source(&src);
                    std::wstring source = src ? src : L"";
                    CoTaskMemFree(src);
                    // After this script the page has posted what it lets set, if anything: no answer means nothing.
                    wv->ExecuteScript(L"[innerWidth, innerHeight, devicePixelRatio].join('x')",
                                      Callback<ICoreWebView2ExecuteScriptCompletedHandler>([ok, source](HRESULT, LPCWSTR r) -> HRESULT {
                                          Log("Map loaded (ok=%d), viewport %s", ok, Narrow(r ? r : L"").c_str());
                                          const std::wstring& tag = g.mapTag;
                                          bool current = !tag.empty() && source.size() >= tag.size() &&
                                                         source.compare(source.size() - tag.size(), tag.size(), tag) == 0;
                                          if (g.mapPending && current) {
                                              g.mapPending = false;
                                              SendMapInfo();
                                          }
                                          return S_OK;
                                      }).Get());
                    return S_OK;
                }).Get(),
                nullptr);
            LoadMap();
            return S_OK;
        }).Get());
    if (FAILED(asked)) {  // no answer will come
        Log("Sampler controller failed: %08lX", asked);
        gMapCreate.Schedule();
    }
}

void CreateUi() {
    int epoch = g.webEpoch;
    HRESULT asked = g.env->CreateCoreWebView2Controller(
        g.main, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([epoch](HRESULT hr, ICoreWebView2Controller* ctl) -> HRESULT {
            if (epoch != g.webEpoch) {  // of a WebView2 that has been replaced meanwhile
                if (ctl) ctl->Close();
                return S_OK;
            }
            if (FAILED(hr) || !ctl) {
                Log("UI controller failed: %08lX", hr);
                FinishReveal();
                gUiCreate.Schedule();
                return S_OK;
            }
            g.uiCtl = ctl;
            if (FAILED(g.uiCtl->get_CoreWebView2(&g.ui)) || !g.ui) {
                Log("UI: no WebView2 in its controller");
                g.uiCtl->Close();
                g.uiCtl.Reset();
                FinishReveal();
                gUiCreate.Schedule();
                return S_OK;
            }
            ComPtr<ICoreWebView2Controller2> c2;
            if (SUCCEEDED(g.uiCtl.As(&c2)))
                c2->put_DefaultBackgroundColor({255, GetRValue(kBackground), GetGValue(kBackground), GetBValue(kBackground)});
            ResizeUi();
            g.uiVisible = false;
            UpdateUiVisibility();
            if (!g.uiVisible) g.uiCtl->put_IsVisible(FALSE);

            ComPtr<ICoreWebView2Settings> s;
            if (SUCCEEDED(g.ui->get_Settings(&s)) && s) {
                s->put_AreDefaultContextMenusEnabled(FALSE);
                s->put_IsStatusBarEnabled(FALSE);
                s->put_IsZoomControlEnabled(FALSE);
                ComPtr<ICoreWebView2Settings3> s3;  // F5, Ctrl+P, Ctrl+F and the like are not part of this UI
                if (SUCCEEDED(s.As(&s3))) s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
            }

            ComPtr<ICoreWebView2_3> w3;
            if (SUCCEEDED(g.ui.As(&w3)) && w3)
                w3->SetVirtualHostNameToFolderMapping(L"app.rgboris", (ExeDir() / L"ui").c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
            else
                Log("UI: this WebView2 Runtime cannot show a folder as a site");

            g.ui->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
                                        [](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* a) -> HRESULT { return OnProcessFailed(false, a); }).Get(),
                                    nullptr);
            g.ui->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                             [](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* a) -> HRESULT {
                                                 LPWSTR text = nullptr;
                                                 if (SUCCEEDED(a->get_WebMessageAsJson(&text)) && text) {
                                                     bool ok = false;
                                                     json::Value v = json::Parse(Narrow(text), &ok);
                                                     if (ok) OnUiMessage(v);
                                                 }
                                                 CoTaskMemFree(text);
                                                 return S_OK;
                                             }).Get(),
                                         nullptr);
            // Only our own page; a dropped .html file becomes the map instead of replacing the UI.
            g.ui->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
                                             [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* a) -> HRESULT {
                                                 LPWSTR uri = nullptr;
                                                 a->get_Uri(&uri);
                                                 std::wstring u = uri ? uri : L"";
                                                 CoTaskMemFree(uri);
                                                 if (u.rfind(L"https://app.rgboris/", 0) == 0) return S_OK;
                                                 a->put_Cancel(TRUE);
                                                 if (u.rfind(L"file:", 0) == 0) SetMapFromDrop(u);
                                                 return S_OK;
                                             }).Get(),
                                         nullptr);
            g.ui->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                                             [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) -> HRESULT {
                                                 a->put_Handled(TRUE);
                                                 return S_OK;
                                             }).Get(),
                                         nullptr);
            g.ui->Navigate(L"https://app.rgboris/index.html");
            return S_OK;
        }).Get());
    if (FAILED(asked)) {  // no answer will come
        Log("UI controller failed: %08lX", asked);
        FinishReveal();
        gUiCreate.Schedule();
    }
}

void CreateWebViews(const std::wstring& extraArgs) {
    g.webArgs = extraArgs;
    auto options = Make<CoreWebView2EnvironmentOptions>();
    std::wstring args =
        L"--disable-features=CalculateNativeWinOcclusion --disable-background-timer-throttling "
        L"--disable-renderer-backgrounding --disable-backgrounding-occluded-windows --autoplay-policy=no-user-gesture-required";
    if (!extraArgs.empty()) args += L" " + extraArgs;
    options->put_AdditionalBrowserArguments(args.c_str());
    fs::path udf = DataDir() / (IsElevated() ? L"WebView2" : L"WebView2-user");
    int epoch = g.webEpoch;
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, udf.c_str(), options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([epoch](HRESULT res, ICoreWebView2Environment* env) -> HRESULT {
            if (epoch != g.webEpoch) return S_OK;  // of a start that has been given up meanwhile
            if (FAILED(res) || !env) {
                Log("WebView2 environment failed: %08lX", res);
                FinishReveal();
                // At the first start the user is told; a WebView2 that had run and is lost is started again quietly.
                if (g.webStarted) gWebRestart.Schedule();
                else MessageBoxW(g.main, L"Could not start the WebView2 Runtime.", L"RGBoris", MB_ICONERROR);
                return S_OK;
            }
            g.webStarted = true;
            g.env = env;
            CreateSampler();
            CreateUi();
            return S_OK;
        }).Get());
    if (FAILED(hr)) {
        Log("CreateCoreWebView2EnvironmentWithOptions: %08lX", hr);
        if (g.webStarted) gWebRestart.Schedule();
    }
}

// Ticks every 4 ms with a high-resolution waitable timer: WM_TIMER is too coarse (15.6 ms) when the window is hidden.
void TickerThread() {
    HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!t) t = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    LARGE_INTEGER due;
    due.QuadPart = -40000;  // 4 ms
    while (IsWindow(g.main)) {
        if (t && SetWaitableTimer(t, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(t, 50);
        else Sleep(4);  // no timer at all: without this the loop would spin
        // A tick that could not be posted (a full message queue) must not stop the ticks for good.
        if (!g.tickPending.exchange(true) && !PostMessageW(g.main, WM_TICK, 0, 0)) g.tickPending = false;
    }
    if (t) CloseHandle(t);
}

void Shutdown() {
    static bool done = false;
    if (done) return;
    done = true;
    RememberPlacement();
    KillTimer(g.main, kTimerSlow);
    Shell_NotifyIconW(NIM_DELETE, &g.nid);
    for (auto& r : g.runners) r->SetSuspended(false);
    for (auto& r : g.runners) r->RequestStop();  // all at once: each blanks its device on its own thread
    for (auto& r : g.runners) r->Stop();
    OpenRgbShutdown();
    if (g.mapCtl) g.mapCtl->Close();
    if (g.uiCtl) g.uiCtl->Close();
    Log("Exit");
}

// ---------- devices ----------

// A device is shown and driven once its hardware is found; the ones not found yet are looked for again every few
// seconds (a monitor switched on later). True when the list of modules changed.
bool UpdatePresence() {
    bool changed = false;
    for (auto& r : g.runners) {
        if (r->present) continue;
        bool here = r->device().Present();
        if (!here && !gTestCopy) continue;  // a test copy shows them all: the tests know these modules
        r->present = true;
        changed = true;
        Log("Device found: %s%s", r->device().Name().c_str(), here ? "" : " (not here; shown in the test copy)");
        if (!gTestCopy) r->Start();
    }
    if (!changed) return false;
    g.modules.clear();
    for (auto& r : g.runners)
        if (r->present)
            for (auto& m : r->device().Modules()) g.modules.push_back(&m);
    return true;
}

void DevicesChanged() {
    RecomputePoints();
    if (g.uiReady) SendInit();
}

// Logitech G HUB is installed: it owns the lighting of Logitech (and Astro) devices.
bool GHubInstalled() {
    wchar_t pf[MAX_PATH] = {};
    if (!GetEnvironmentVariableW(L"ProgramW6432", pf, MAX_PATH) && !GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH))
        return false;
    std::error_code ec;
    return fs::exists(fs::path(pf) / L"LGHUB", ec);
}

// Looks for the devices with the built-in OpenRGB, on its own thread, once the window is there. OpenRGB leaves alone
// what the driver DLLs drive, and Logitech devices when G HUB is installed.
void StartOpenRgb() {
    OpenRgbOptions o;
    o.configDir = ((gTestCopy ? DataDir() / L"test" : DataDir()) / L"OpenRGB").wstring();  // a test copy keeps its own
    if (GHubInstalled()) {
        o.hidIgnore.push_back({0x046D, -1});  // Logitech
        o.hidIgnore.push_back({0x9886, -1});  // Astro
    }
    for (auto& id : g.driverHidIds) o.hidIgnore.push_back(id);
    HWND main = g.main;
    Log("OpenRGB: looking for devices");
    OpenRgbDetect(o, [main]() { PostMessageW(main, WM_OPENRGB, 0, 0); });
}

// The devices OpenRGB found join the others: a frame for each zone, driven like RGBoris's own.
void AddOpenRgbDevices() {
    auto found = OpenRgbTakeDevices();
    Log("OpenRGB: %d device(s)", (int)found.size());
    for (auto& d : found) {
        Log("OpenRGB: %s, %d zone(s)", d->Name().c_str(), (int)d->Modules().size());
        for (auto& m : d->Modules())  // the ids presets keep their frames under
            Log("OpenRGB:   %s = %s, %d LED(s)", m.id.c_str(), m.name.c_str(), (int)m.leds.size());
        g.runners.push_back(std::make_unique<DeviceRunner>(std::move(d)));
    }
    if (UpdatePresence()) DevicesChanged();
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g.taskbarCreated && msg) {
        AddTrayIcon();
        return 0;
    }
    LRESULT handled = 0;
    if (g.caption.handle(hwnd, msg, wp, lp, handled)) return handled;
    switch (msg) {
    case WM_SYSCOMMAND:
        // A lone Alt or F10 would enter an invisible menu mode (no menu bar): caption hover and the app's
        // shortcuts stop until Escape. Alt+Space and a right click on the caption still open the system menu.
        if ((wp & 0xFFF0) == SC_KEYMENU && lp == 0) return 0;
        break;
    case WM_SIZE:
        ResizeUi();
        UpdateUiVisibility();
        InvalidateRect(hwnd, nullptr, FALSE);  // the caption strip height differs between normal and maximized
        if (wp != SIZE_MINIMIZED && (wp == SIZE_MAXIMIZED) != g.settings.maximized) RememberPlacement();  // drags: WM_EXITSIZEMOVE
        return 0;
    case WM_EXITSIZEMOVE:
        RememberPlacement();
        return 0;
    case WM_ERASEBKGND:
        return 1;  // WM_PAINT fills everything, including the caption strip
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        PaintMain(dc, ps.rcPaint);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DPICHANGED: {
        const RECT& r = *(const RECT*)lp;
        SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        win11::Caption::palette(hwnd, true, kBackground, kForeground);
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case WM_SHOWWINDOW:
        PostMessageW(hwnd, WM_APP + 3, 0, 0);
        break;
    case WM_APP + 3:
        UpdateUiVisibility();
        return 0;
    case WM_OPENRGB:
        AddOpenRgbDevices();
        return 0;
    case WM_CHOOSE_MAP:
        ChooseMap();
        return 0;
    case WM_MOVE:
        if (g.uiCtl) g.uiCtl->NotifyParentWindowPositionChanged();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize = {Dip(kMinWidthDip), Dip(kMinHeightDip)};
        return 0;
    }
    case WM_TICK:
        g.tickPending = false;
        TryCapture();
        return 0;
    case WM_TIMER:
        if (wp == kTimerSlow) {
            RecoverWebViews();
            CheckMapChanged();
            if (++g.presenceTicks % 7 == 0 && UpdatePresence()) DevicesChanged();  // every 5 s
            SendStatusIfChanged();
        } else if (wp == kTimerReveal) {
            Log("UI did not report a painted frame in time");
            FinishReveal();
        }
        return 0;
    case WM_TRAY:
        if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) ShowMain();
        else if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) ShowTrayMenu();
        return 0;
    case WM_SHOW_MAIN:
        ShowMain();
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMSUSPEND) {
            g.suspended = true;
            for (auto& r : g.runners) r->SetSuspended(true);
            Log("System suspend");
        } else if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) {
            if (g.suspended) Log("System resume");
            g.suspended = false;
            for (auto& r : g.runners) r->SetSuspended(false);
        }
        return TRUE;
    case WM_CLOSE:
        RememberPlacement();
        ShowWindow(hwnd, SW_HIDE);  // keep running in the tray
        UpdateUiVisibility();
        return 0;
    case WM_ENDSESSION:
        if (wp) Shutdown();
        return 0;
    case WM_DESTROY:
        Shutdown();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmdLine, int) {
    // RGBoris starts in the tray; starting it again while it runs opens the window.
    // --task: started by the RGBoris task (at logon or on demand), --elevated: from the UAC prompt,
    // --no-elevate: a test copy (see kMainClass), --show: open the window right away.
    bool show = HasArg(cmdLine, L"--show");
    bool fromTask = HasArg(cmdLine, L"--task");
    gTestCopy = HasArg(cmdLine, L"--no-elevate");
    bool mayElevate = !fromTask && !HasArg(cmdLine, L"--elevated") && !gTestCopy;
    if (gTestCopy) {
        kMainClass = L"RGBorisDev";
        kInstanceMutex = L"Local\\RGBoris.Dev";
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    // From the installer (setup/setup.cpp), which runs with administrator rights: the task that starts RGBoris
    // with rights (at logon, like a fresh install, unless an earlier task had that switched off), then RGBoris itself,
    // opened. --unregister-task: the uninstaller removes the task.
    if (HasArg(cmdLine, L"--register-task")) {  // no log file here: the RGBoris it starts writes the log
        ElevationTask task = QueryElevationTask();
        if (!RegisterElevationTask(task.exists ? task.autostart : true) || !RunElevationTask()) return 1;
        WaitForInstance(15000, true);
        return 0;
    }
    if (HasArg(cmdLine, L"--unregister-task")) {
        return DeleteElevationTask() ? 0 : 1;
    }
    if (HWND other = FindWindowW(kMainClass, nullptr)) {
        if (!fromTask) ShowInstance(other);
        return 0;
    }
    if (mayElevate && !IsElevated() && HandOverToElevated(show)) return 0;

    // Without rights the mutex of an elevated instance cannot even be opened: access denied also means "running".
    HANDLE single = CreateMutexW(nullptr, TRUE, kInstanceMutex);
    if (!single || GetLastError() == ERROR_ALREADY_EXISTS) {
        WaitForInstance(5000, !fromTask);
        return 0;
    }
    timeBeginPeriod(1);
    LogInit(DataDir() / (gTestCopy ? L"rgboris-test.log" : L"rgboris.log"));  // a test copy must not mix into the real log
    Log("Start (elevated=%d): %s", IsElevated(), Narrow(cmdLine).c_str());
    if (IsElevated() && !gTestCopy) {  // a test copy leaves the task of the installed RGBoris alone
        ElevationTask task = QueryElevationTask();
        if (!task.exists || !task.matchesExe) RegisterElevationTask(task.autostart);
    }

    g.inst = inst;
    if (gTestCopy) SetDocumentsDir(DataDir() / L"test" / L"Documents");  // the tests never touch the user's own
    g.presetsDir = DocumentsDir() / L"Presets";
    g.mapsDir = DocumentsDir() / L"Maps";
    LoadSettings();
    InstallBundledContent();
    SaveSettings();
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g.wic));
    g.capW = (int)kMapW * g.settings.captureScale;
    g.capH = (int)kMapH * g.settings.captureScale;

    // Devices: driver DLLs from the drivers folder next to RGBoris (DRIVERS.md); OpenRGB looks for everything else
    // once the window is up.
    for (auto& d : LoadDriverPlugins(ExeDir() / L"drivers", g.driverHidIds))
        g.runners.push_back(std::make_unique<DeviceRunner>(std::move(d)));
    UpdatePresence();

    // Preset.
    Preset p;
    auto names = ListPresets();
    if (!LoadPresetFile(g.settings.lastPreset, p) && !(names.size() && LoadPresetFile(names.front(), p))) p.name = "Default";
    g.preset = p;
    RecomputePoints();

    // Windows.
    HICON icon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = MainProc;
    wc.hInstance = inst;
    wc.hIcon = icon;
    wc.hIconSm = icon;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    g.background = CreateSolidBrush(kBackground);
    wc.lpszClassName = kMainClass;
    RegisterClassExW(&wc);
    WNDCLASSEXW sc{sizeof sc};
    sc.lpfnWndProc = DefWindowProcW;
    sc.hInstance = inst;
    sc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    sc.lpszClassName = kSamplerClass;
    RegisterClassExW(&sc);

    g.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    // Native Windows 11 caption buttons over an app-drawn top strip (src/win11_caption.h).
    g.main = CreateWindowExW(0, kMainClass, gTestCopy ? L"RGBoris (test copy)" : L"RGBoris", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 1240, 820,
                             nullptr, nullptr, inst, nullptr);
    ChangeWindowMessageFilterEx(g.main, WM_SHOW_MAIN, MSGFLT_ALLOW, nullptr);  // a start without rights shows this window
    win11::Caption::palette(g.main, true, kBackground, kForeground);
    g.caption.sync(g.main);
    SetWindowPos(g.main, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    PlaceMain();
    LoadArtwork();
    // The sampler stays "visible" but off-screen so Chromium keeps rendering the map while RGBoris is in the tray.
    g.sampler = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kSamplerClass, L"RGBoris sampler", WS_POPUP, -32000,
                                -32000, g.capW, g.capH, nullptr, nullptr, inst, nullptr);
    ShowWindow(g.sampler, SW_SHOWNOACTIVATE);
    AddTrayIcon();
    StartOpenRgb();

    if (show) ShowMain();
    // --debug-port=N: Chromium remote debugging for the UI and the map (development only).
    std::wstring extra;
    if (const wchar_t* dp = wcsstr(cmdLine, L"--debug-port=")) extra = L"--remote-debugging-port=" + std::to_wstring(_wtoi(dp + 13));
    CreateWebViews(extra);
    std::thread(TickerThread).detach();
    SetTimer(g.main, kTimerSlow, 700, nullptr);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    timeEndPeriod(1);
    // COM objects go before COM itself, not with the program's globals after it.
    g.map.Reset();
    g.mapCtl.Reset();
    g.ui.Reset();
    g.uiCtl.Reset();
    g.env.Reset();
    g.artwork.Reset();
    g.wic.Reset();
    mirror::Close();
    CoUninitialize();
    ReleaseMutex(single);
    return 0;
}
