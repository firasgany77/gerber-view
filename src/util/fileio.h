// UTF-8 path aware file helpers (std::filesystem based).
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace fio {

// Converts a UTF-8 string to a filesystem path (works on Windows too).
std::filesystem::path P(const std::string& utf8);
// Converts a filesystem path to a UTF-8 string.
std::string U(const std::filesystem::path& p);

bool ReadFile(const std::string& path, std::string& out);
bool WriteFile(const std::string& path, const std::string& data);
bool WriteFile(const std::string& path, const void* data, size_t n);
bool Exists(const std::string& path);
bool IsDir(const std::string& path);
bool MkdirAll(const std::string& path);
bool Rename(const std::string& from, const std::string& to);
bool Remove(const std::string& path);
// Entries of a directory (full paths, sorted by name).
std::vector<std::string> ReadDir(const std::string& dir);
std::string TempDir();
// Per-user configuration directory (%AppData% on Windows, ~/.config elsewhere).
std::string UserConfigDir();
std::string HomeDir();
std::string Abs(const std::string& p);

}  // namespace fio
