// RGBoris setup: one exe with everything inside (payload made by pack.cpp). Started, it asks for administrator
// rights once (UAC) and then, without further questions:
//   - stops a running RGBoris,
//   - puts RGBoris into Program Files\RGBoris (an update replaces the files in place),
//   - installs PawnIO (the driver RAM and board lighting need) when it is missing,
//   - adds RGBoris to Start and to Settings > Apps (with this setup, payload removed, as its uninstaller),
//   - registers the RGBoris task (administrator rights without a prompt, start at logon) and opens RGBoris.
// --uninstall removes all of that again (PawnIO only if this setup installed it); maps, presets and settings of
// the user stay. --extract <folder> only unpacks (tests: no rights, nothing else changes).
#include <windows.h>
#include <commctrl.h>
#include <compressapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t kTitle[] = L"RGBoris Setup";
constexpr wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\RGBoris";
constexpr wchar_t kPawnIoKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PawnIO";
constexpr char kPawnIoEntry[] = "_pawnio/PawnIO_setup.exe";  // goes to a temporary folder, not into Program Files

struct Entry {
    std::string path;  // UTF-8, '/'
    const char* data;
    uint64_t size;
};

// ---------- small helpers ----------

std::wstring Widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::wstring SelfPath() {
    wchar_t p[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH * 2);
    return std::wstring(p, n);
}

fs::path KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    fs::path r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) r = p;
    CoTaskMemFree(p);
    return r;
}

fs::path InstallDir() { return KnownFolder(FOLDERID_ProgramFiles) / L"RGBoris"; }

// The temporary folder, without an exception when Windows cannot name one.
fs::path TempDir() {
    std::error_code ec;
    fs::path t = fs::temp_directory_path(ec);
    return ec || t.empty() ? KnownFolder(FOLDERID_LocalAppData) / L"Temp" : t;
}
fs::path ShortcutPath() { return KnownFolder(FOLDERID_CommonPrograms) / L"RGBoris.lnk"; }

bool IsElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION el{};
    DWORD sz = 0;
    bool r = GetTokenInformation(token, TokenElevation, &el, sizeof el, &sz) && el.TokenIsElevated;
    CloseHandle(token);
    return r;
}

bool HasArg(int argc, wchar_t** argv, const wchar_t* a) {
    for (int i = 1; i < argc; ++i)
        if (_wcsicmp(argv[i], a) == 0) return true;
    return false;
}

std::wstring ArgAfter(int argc, wchar_t** argv, const wchar_t* a) {
    for (int i = 1; i + 1 < argc; ++i)
        if (_wcsicmp(argv[i], a) == 0) return argv[i + 1];
    return {};
}

// Runs a program and waits for it; its exit code, or -1 when it could not start.
int RunAndWait(const std::wstring& exe, const std::wstring& args, DWORD timeoutMs = 120000) {
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return -1;
    CloseHandle(pi.hThread);
    DWORD code = (DWORD)-1;
    if (WaitForSingleObject(pi.hProcess, timeoutMs) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return (int)code;
}

bool KeyExists(const wchar_t* key) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_READ | KEY_WOW64_64KEY, &h) != ERROR_SUCCESS) return false;
    RegCloseKey(h);
    return true;
}

std::wstring RegString(const wchar_t* key, const wchar_t* name) {
    wchar_t buf[1024] = {};
    DWORD size = sizeof buf - 2;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, buf, &size) != ERROR_SUCCESS)
        return {};
    return buf;
}

// ---------- payload ----------

bool LoadPayload(std::string& raw, std::vector<Entry>& entries) {
    HRSRC res = FindResourceW(nullptr, L"PAYLOAD", RT_RCDATA);
    HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
    const void* packed = mem ? LockResource(mem) : nullptr;
    DWORD packedSize = res ? SizeofResource(nullptr, res) : 0;
    if (!packed || !packedSize) return false;
    DECOMPRESSOR_HANDLE d = nullptr;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &d)) return false;
    SIZE_T need = 0;
    Decompress(d, packed, packedSize, nullptr, 0, &need);
    raw.resize(need);
    SIZE_T got = 0;
    bool ok = need && Decompress(d, packed, packedSize, raw.data(), raw.size(), &got);
    CloseDecompressor(d);
    if (!ok || raw.compare(0, 8, "RGBPACK1") != 0) return false;
    size_t at = 8;
    auto take = [&](void* out, size_t n) {
        if (at + n > raw.size()) return false;
        memcpy(out, raw.data() + at, n);
        at += n;
        return true;
    };
    uint32_t count = 0;
    if (!take(&count, 4)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t len = 0;
        uint64_t size = 0;
        if (!take(&len, 4) || at + len > raw.size()) return false;
        std::string path = raw.substr(at, len);
        at += len;
        if (!take(&size, 8) || at + size > raw.size()) return false;
        entries.push_back({path, raw.data() + at, size});
        at += (size_t)size;
    }
    return true;
}

bool WriteFileAll(const fs::path& p, const char* data, uint64_t size) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    for (int attempt = 0; attempt < 20; ++attempt) {  // an exe that just stopped may stay locked for a moment
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        if (out) {
            out.write(data, (std::streamsize)size);
            if (out) return true;
        }
        Sleep(250);
    }
    return false;
}

// ---------- the work, shown by a progress dialog ----------

std::mutex gTextLock;
std::wstring gStep;   // what is being done, for the dialog
std::wstring gError;  // empty = fine
std::atomic<bool> gDone{false};

void Step(const std::wstring& s) {
    std::lock_guard<std::mutex> l(gTextLock);
    gStep = s;
}

void Fail(const std::wstring& s) {
    std::lock_guard<std::mutex> l(gTextLock);
    if (gError.empty()) gError = s;
}

// Stops every running RGBoris, whichever folder it runs from: its own shutdown first (lights off, devices
// released), then the process ends.
void StopRgboris() {
    for (int round = 0; round < 5; ++round) {
        HWND h = FindWindowW(L"RGBorisMain", nullptr);
        if (!h) return;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        DWORD_PTR r = 0;
        SendMessageTimeoutW(h, WM_ENDSESSION, TRUE, 0, SMTO_ABORTIFHUNG, 5000, &r);
        if (HANDLE p = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid)) {
            TerminateProcess(p, 0);
            WaitForSingleObject(p, 5000);
            CloseHandle(p);
        }
    }
}

// The uninstaller: this setup without its payload.
bool WriteUninstaller(const fs::path& to) {
    std::error_code ec;
    fs::copy_file(SelfPath(), to, fs::copy_options::overwrite_existing, ec);
    if (ec) return false;
    HANDLE u = BeginUpdateResourceW(to.c_str(), FALSE);
    if (!u) return false;
    UpdateResourceW(u, RT_RCDATA, L"PAYLOAD", MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL), nullptr, 0);
    return EndUpdateResourceW(u, FALSE) != FALSE;
}

bool MakeShortcut(const fs::path& lnk, const fs::path& target) {
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return false;
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(target.parent_path().c_str());
    link->SetDescription(L"RGBoris lighting");
    return SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Save(lnk.c_str(), TRUE));
}

void SetValue(HKEY k, const wchar_t* name, const std::wstring& v) {
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}

void SetValue(HKEY k, const wchar_t* name, DWORD v) { RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&v, sizeof v); }

std::wstring FileVersion(const fs::path& exe) {
    DWORD dummy = 0, size = GetFileVersionInfoSizeW(exe.c_str(), &dummy);
    std::vector<BYTE> buf(size);
    VS_FIXEDFILEINFO* fi = nullptr;
    UINT len = 0;
    if (!size || !GetFileVersionInfoW(exe.c_str(), 0, size, buf.data()) || !VerQueryValueW(buf.data(), L"\\", (void**)&fi, &len))
        return L"1.0";
    return std::to_wstring(HIWORD(fi->dwFileVersionMS)) + L"." + std::to_wstring(LOWORD(fi->dwFileVersionMS)) + L"." +
           std::to_wstring(HIWORD(fi->dwFileVersionLS));
}

void Install() {
    std::string raw;
    std::vector<Entry> entries;
    Step(L"Preparing…");
    if (!LoadPayload(raw, entries)) return Fail(L"The setup file is damaged. Download it again.");

    Step(L"Stopping RGBoris…");
    StopRgboris();

    Step(L"Copying files…");
    fs::path dir = InstallDir(), temp = TempDir() / L"RGBoris-setup";
    std::error_code ec;
    for (const wchar_t* d : {L"ui", L"maps", L"presets"}) fs::remove_all(dir / d, ec);  // files an update dropped
    uint64_t bytes = 0;
    fs::path pawnio;
    for (auto& e : entries) {
        bool isPawnIo = e.path == kPawnIoEntry;
        fs::path to = isPawnIo ? temp / L"PawnIO_setup.exe" : dir / fs::path(Widen(e.path)).make_preferred();
        if (!WriteFileAll(to, e.data, e.size)) return Fail(L"Could not write " + to.wstring());
        if (isPawnIo) pawnio = to;
        else bytes += e.size;
    }
    if (!WriteUninstaller(dir / L"uninstall.exe")) return Fail(L"Could not write the uninstaller.");

    bool pawnioInstalled = false;
    if (!KeyExists(kPawnIoKey) && !pawnio.empty()) {
        Step(L"Installing PawnIO…");
        int code = RunAndWait(pawnio.wstring(), L"-install -silent");
        pawnioInstalled = KeyExists(kPawnIoKey);
        if (!pawnioInstalled) Fail(L"PawnIO could not be installed (code " + std::to_wstring(code) + L"). RAM lighting will not work.");
    }
    fs::remove_all(temp, ec);

    Step(L"Registering RGBoris…");
    fs::path exe = dir / L"RGBoris.exe";
    HKEY k = nullptr;
    DWORD disp = 0;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, nullptr, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY, nullptr, &k, &disp) ==
        ERROR_SUCCESS) {
        DWORD had = 0, hadSize = sizeof had;
        RegGetValueW(k, nullptr, L"InstalledPawnIO", RRF_RT_REG_DWORD, nullptr, &had, &hadSize);
        SetValue(k, L"DisplayName", L"RGBoris");
        SetValue(k, L"DisplayIcon", exe.wstring());
        SetValue(k, L"DisplayVersion", FileVersion(exe));
        SetValue(k, L"Publisher", L"RGBoris");
        SetValue(k, L"InstallLocation", dir.wstring());
        SetValue(k, L"UninstallString", L"\"" + (dir / L"uninstall.exe").wstring() + L"\" --uninstall");
        SetValue(k, L"QuietUninstallString", L"\"" + (dir / L"uninstall.exe").wstring() + L"\" --uninstall --quiet");
        SetValue(k, L"NoModify", 1);
        SetValue(k, L"NoRepair", 1);
        SetValue(k, L"EstimatedSize", (DWORD)(bytes / 1024));
        SetValue(k, L"InstalledPawnIO", (had || pawnioInstalled) ? 1u : 0u);  // ours to remove on uninstall
        RegCloseKey(k);
    }
    MakeShortcut(ShortcutPath(), exe);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);

    Step(L"Starting RGBoris…");
    if (RunAndWait(exe.wstring(), L"--register-task", 30000) != 0) Fail(L"Could not register the RGBoris task.");
}

void Uninstall() {
    fs::path dir = InstallDir(), exe = dir / L"RGBoris.exe";
    std::error_code ec;
    Step(L"Stopping RGBoris…");
    if (fs::exists(exe, ec)) RunAndWait(exe.wstring(), L"--unregister-task", 30000);
    StopRgboris();

    Step(L"Removing files…");
    DWORD ours = 0, size = sizeof ours;
    RegGetValueW(HKEY_LOCAL_MACHINE, kUninstallKey, L"InstalledPawnIO", RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, nullptr, &ours, &size);
    fs::remove_all(dir, ec);
    if (fs::exists(dir, ec)) {  // something kept a file open: gone after the next restart
        // Without exceptions: a folder that cannot be read here is exactly the case this is for.
        for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            MoveFileExW(it->path().c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
    fs::remove(ShortcutPath(), ec);

    if (ours && KeyExists(kPawnIoKey)) {
        Step(L"Removing PawnIO…");
        std::wstring quiet = RegString(kPawnIoKey, L"QuietUninstallString");
        int argsAt = quiet.size() > 1 && quiet[0] == L'"' ? (int)quiet.find(L'"', 1) : -1;
        if (argsAt > 0) RunAndWait(quiet.substr(1, argsAt - 1), quiet.substr(argsAt + 1));
    }
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, KEY_WOW64_64KEY, 0);
}

// A progress dialog (Windows' own task dialog) while the work runs on another thread.
HRESULT CALLBACK ProgressProc(HWND h, UINT msg, WPARAM, LPARAM, LONG_PTR) {
    static std::wstring shown;
    switch (msg) {
    case TDN_CREATED:
        SendMessageW(h, TDM_SET_MARQUEE_PROGRESS_BAR, TRUE, 0);
        SendMessageW(h, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 30);
        SendMessageW(h, TDM_ENABLE_BUTTON, IDCANCEL, FALSE);  // half an installation is worse than a whole one
        break;
    case TDN_TIMER: {
        std::wstring step;
        {
            std::lock_guard<std::mutex> l(gTextLock);
            step = gStep;
        }
        if (step != shown) {
            shown = step;
            SendMessageW(h, TDM_SET_ELEMENT_TEXT, TDE_CONTENT, (LPARAM)shown.c_str());
        }
        if (gDone) {
            SendMessageW(h, TDM_ENABLE_BUTTON, IDCANCEL, TRUE);
            SendMessageW(h, TDM_CLICK_BUTTON, IDCANCEL, 0);
        }
        break;
    }
    case TDN_BUTTON_CLICKED:
        return gDone ? S_OK : S_FALSE;
    }
    return S_OK;
}

void RunWithProgress(void (*work)(), const wchar_t* heading, bool quiet) {
    std::thread t([work] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        work();
        CoUninitialize();
        gDone = true;
    });
    if (!quiet) {
        TASKDIALOGCONFIG c{sizeof c};
        c.hInstance = GetModuleHandleW(nullptr);
        c.dwFlags = TDF_SHOW_MARQUEE_PROGRESS_BAR | TDF_CALLBACK_TIMER | TDF_USE_HICON_MAIN | TDF_SIZE_TO_CONTENT;
        c.hMainIcon = (HICON)LoadImageW(c.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, 0);
        c.pszWindowTitle = kTitle;
        c.pszMainInstruction = heading;
        c.pszContent = L"Preparing…";
        c.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        c.pfCallback = ProgressProc;
        TaskDialogIndirect(&c, nullptr, nullptr, nullptr);
    }
    t.join();
}

void Message(const std::wstring& heading, const std::wstring& text, PCWSTR icon) {
    TASKDIALOGCONFIG c{sizeof c};
    c.hInstance = GetModuleHandleW(nullptr);
    c.pszWindowTitle = kTitle;
    c.pszMainIcon = icon;
    c.pszMainInstruction = heading.c_str();
    c.pszContent = text.c_str();
    c.dwCommonButtons = TDCBF_OK_BUTTON;
    TaskDialogIndirect(&c, nullptr, nullptr, nullptr);
}

int Extract(const fs::path& to) {
    std::string raw;
    std::vector<Entry> entries;
    if (!LoadPayload(raw, entries)) return 3;
    for (auto& e : entries)
        if (!WriteFileAll(to / fs::path(Widen(e.path)).make_preferred(), e.data, e.size)) return 4;
    return WriteUninstaller(to / L"uninstall.exe") ? 0 : 5;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::wstring extract = ArgAfter(argc, argv, L"--extract");
    if (!extract.empty()) return Extract(extract);

    bool uninstall = HasArg(argc, argv, L"--uninstall"), quiet = HasArg(argc, argv, L"--quiet");
    if (!IsElevated()) {  // the one question: Windows asks for administrator rights
        std::wstring args = uninstall ? L"--uninstall" : L"";
        if (quiet) args += L" --quiet";
        SHELLEXECUTEINFOW sei{sizeof sei};
        std::wstring self = SelfPath();
        sei.lpVerb = L"runas";
        sei.lpFile = self.c_str();
        sei.lpParameters = args.c_str();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);  // declined: nothing changes
        return 0;
    }

    if (uninstall) {
        // The uninstaller lives in the folder it removes: it works from a copy in TEMP (deleted at the next restart).
        fs::path self = SelfPath();
        std::error_code ec;
        if (!HasArg(argc, argv, L"--from-temp") && fs::equivalent(self.parent_path(), InstallDir(), ec)) {
            fs::path copy = TempDir() / L"RGBoris-uninstall.exe";
            fs::copy_file(self, copy, fs::copy_options::overwrite_existing, ec);
            std::wstring cmd = L"\"" + copy.wstring() + L"\" --uninstall --from-temp" + (quiet ? L" --quiet" : L"");
            STARTUPINFOW si{sizeof si};
            PROCESS_INFORMATION pi{};
            if (!ec && CreateProcessW(copy.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                return 0;
            }
        }
        RunWithProgress(Uninstall, L"Removing RGBoris", quiet);
        if (HasArg(argc, argv, L"--from-temp")) MoveFileExW(self.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        if (!quiet)
            Message(gError.empty() ? L"RGBoris was removed" : L"RGBoris was removed with problems",
                    gError.empty() ? L"Your maps and presets stay in Documents\\RGBoris." : gError,
                    gError.empty() ? TD_INFORMATION_ICON : TD_WARNING_ICON);
        return gError.empty() ? 0 : 1;
    }

    RunWithProgress(Install, L"Installing RGBoris", quiet);
    if (!gError.empty() && !quiet) Message(L"RGBoris setup ran into a problem", gError, TD_ERROR_ICON);
    return gError.empty() ? 0 : 1;
}
