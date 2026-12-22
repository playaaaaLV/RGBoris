#include "util.h"

#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>

std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

bool ReadFileBytes(const fs::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

bool WriteFileBytes(const fs::path& p, const std::string& data) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    for (size_t done = 0; ok && done < data.size();) {
        DWORD n = 0;
        ok = WriteFile(f, data.data() + done, (DWORD)std::min<size_t>(data.size() - done, 1u << 20), &n, nullptr) && n;
        done += n;
    }
    // On the disk before it takes the old file's place: a power cut leaves the old file or the new one, never an
    // empty one under the final name. A volume that cannot do this still gets the file, as it always did.
    if (ok) FlushFileBuffers(f);
    CloseHandle(f);
    if (ok && MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(tmp.c_str());
    return false;
}

fs::path ExeDir() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
    return fs::path(std::wstring(buf, n)).parent_path();
}

static fs::path KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    fs::path result;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) result = p;
    CoTaskMemFree(p);
    return result;
}

fs::path DataDir() { return KnownFolder(FOLDERID_LocalAppData) / L"RGBoris"; }
static fs::path gDocumentsDir;
void SetDocumentsDir(const fs::path& dir) { gDocumentsDir = dir; }
fs::path DocumentsDir() { return gDocumentsDir.empty() ? KnownFolder(FOLDERID_Documents) / L"RGBoris" : gDocumentsDir; }

bool IsElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION el{};
    DWORD sz = 0;
    bool r = GetTokenInformation(token, TokenElevation, &el, sizeof el, &sz) && el.TokenIsElevated;
    CloseHandle(token);
    return r;
}

static std::mutex g_logMutex;
static FILE* g_log = nullptr;
static fs::path g_logFile;
static uintmax_t g_logSize = 0;
constexpr uintmax_t kLogLimit = 2 * 1024 * 1024;

// Opens the log, first moving a full one aside as .old (the one .old before it goes): the log never takes more
// than two files of 2 MB, however long RGBoris runs.
static void OpenLog() {
    std::error_code ec;
    if (fs::exists(g_logFile, ec) && fs::file_size(g_logFile, ec) > kLogLimit) {
        fs::path old = g_logFile;
        old += L".old";
        fs::rename(g_logFile, old, ec);
    }
    g_log = _wfsopen(g_logFile.c_str(), L"a", _SH_DENYWR);
    uintmax_t size = fs::file_size(g_logFile, ec);
    g_logSize = ec || size > kLogLimit ? 0 : size;  // a full log that could not be moved: looked at again 2 MB later
}

void LogInit(const fs::path& file) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logFile = file;
    OpenLog();
}

void Log(const char* fmt, ...) {
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[2200];
    snprintf(line, sizeof line, "%04d-%02d-%02d %02d:%02d:%02d.%03d [%5lu] %s\n", t.wYear, t.wMonth, t.wDay, t.wHour,
             t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentThreadId(), msg);
    std::lock_guard<std::mutex> lock(g_logMutex);
    OutputDebugStringA(line);
    if (g_log) {
        fputs(line, g_log);
        fflush(g_log);
        g_logSize += strlen(line);
        if (g_logSize > kLogLimit) {  // full while running, not only at the next start
            fclose(g_log);
            g_log = nullptr;
            OpenLog();
        }
    }
}

std::string HexBytes(const uint8_t* p, size_t n) {
    std::string s;
    char b[4];
    for (size_t i = 0; i < n; ++i) {
        snprintf(b, sizeof b, i ? " %02X" : "%02X", p[i]);
        s += b;
    }
    return s;
}
