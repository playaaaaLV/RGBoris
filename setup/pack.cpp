// Packs files into the installer's payload (build step, see build.ps1):
//   rgboris_pack <out> <dest>=<source> ...
// A source folder adds every file under it, below <dest> ("." = the top). The payload is one LZMS-compressed
// block (Windows Compression API) of: "RGBPACK1", file count, then per file its path (UTF-8, '/'), size and bytes.
#include <windows.h>
#include <compressapi.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static std::string Utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

static void Put32(std::string& o, uint32_t v) { o.append((const char*)&v, 4); }
static void Put64(std::string& o, uint64_t v) { o.append((const char*)&v, 8); }

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        fwprintf(stderr, L"usage: rgboris_pack <out> <dest>=<source> ...\n");
        return 2;
    }
    std::vector<std::pair<std::string, fs::path>> files;
    for (int i = 2; i < argc; ++i) {
        std::wstring a = argv[i];
        size_t eq = a.find(L'=');
        if (eq == std::wstring::npos) return fwprintf(stderr, L"bad argument: %s\n", argv[i]), 2;
        std::wstring dest = a.substr(0, eq);
        fs::path src = a.substr(eq + 1);
        if (fs::is_directory(src)) {
            for (auto& e : fs::recursive_directory_iterator(src)) {
                if (!e.is_regular_file()) continue;
                fs::path rel = fs::relative(e.path(), src);
                fs::path d = dest == L"." ? rel : fs::path(dest) / rel;
                files.push_back({Utf8(d.generic_wstring()), e.path()});
            }
        } else if (fs::is_regular_file(src)) {
            files.push_back({Utf8(fs::path(dest).generic_wstring()), src});
        } else {
            return fwprintf(stderr, L"missing: %s\n", src.c_str()), 1;
        }
    }
    std::string raw = "RGBPACK1";
    Put32(raw, (uint32_t)files.size());
    for (auto& [dest, src] : files) {
        std::ifstream in(src, std::ios::binary);
        std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!in && !in.eof()) return fwprintf(stderr, L"cannot read %s\n", src.c_str()), 1;
        Put32(raw, (uint32_t)dest.size());
        raw += dest;
        Put64(raw, data.size());
        raw += data;
    }
    COMPRESSOR_HANDLE c = nullptr;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &c)) return fwprintf(stderr, L"no compressor\n"), 1;
    SIZE_T need = 0;
    Compress(c, raw.data(), raw.size(), nullptr, 0, &need);
    std::string packed(need, '\0');
    SIZE_T got = 0;
    if (!Compress(c, raw.data(), raw.size(), packed.data(), packed.size(), &got)) return fwprintf(stderr, L"compress failed\n"), 1;
    CloseCompressor(c);
    packed.resize(got);
    std::ofstream out(argv[1], std::ios::binary | std::ios::trunc);
    out.write(packed.data(), (std::streamsize)packed.size());
    if (!out) return fwprintf(stderr, L"cannot write %s\n", argv[1]), 1;
    wprintf(L"%zu files, %zu bytes -> %zu bytes\n", files.size(), raw.size(), packed.size());
    return 0;
}
