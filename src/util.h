#pragma once
#include <windows.h>

#include <cstdarg>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

std::wstring Widen(const std::string& s);
std::string Narrow(const std::wstring& s);

bool ReadFileBytes(const fs::path& p, std::string& out);
bool WriteFileBytes(const fs::path& p, const std::string& data);

fs::path ExeDir();
fs::path DataDir();       // %LOCALAPPDATA%\RGBoris
fs::path DocumentsDir();  // Documents\RGBoris, or what SetDocumentsDir chose
void SetDocumentsDir(const fs::path& dir);  // a test copy's own maps and presets

bool IsElevated();

void LogInit(const fs::path& file);
void Log(const char* fmt, ...);

std::string HexBytes(const uint8_t* p, size_t n);
