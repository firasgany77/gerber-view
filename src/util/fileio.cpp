#include "fileio.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace fs = std::filesystem;

namespace fio {

fs::path P(const std::string& utf8) {
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
#else
    return fs::u8path(utf8);
#endif
}

std::string U(const fs::path& p) {
#if defined(__cpp_char8_t)
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
#else
    return p.u8string();
#endif
}

bool ReadFile(const std::string& path, std::string& out) {
    std::ifstream f(P(path), std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    std::streamoff n = f.tellg();
    if (n < 0) return false;
    f.seekg(0, std::ios::beg);
    out.resize((size_t)n);
    if (n > 0) f.read(&out[0], n);
    return (bool)f || f.eof();
}

bool WriteFile(const std::string& path, const void* data, size_t n) {
    std::ofstream f(P(path), std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write((const char*)data, (std::streamsize)n);
    return (bool)f;
}

bool WriteFile(const std::string& path, const std::string& data) { return WriteFile(path, data.data(), data.size()); }

bool Exists(const std::string& path) {
    std::error_code ec;
    return fs::exists(P(path), ec);
}

bool IsDir(const std::string& path) {
    std::error_code ec;
    return fs::is_directory(P(path), ec);
}

bool MkdirAll(const std::string& path) {
    std::error_code ec;
    fs::create_directories(P(path), ec);
    return fs::is_directory(P(path), ec);
}

bool Rename(const std::string& from, const std::string& to) {
    std::error_code ec;
    fs::rename(P(from), P(to), ec);
    return !ec;
}

bool Remove(const std::string& path) {
    std::error_code ec;
    return fs::remove(P(path), ec);
}

std::vector<std::string> ReadDir(const std::string& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (auto it = fs::directory_iterator(P(dir), ec); !ec && it != fs::directory_iterator(); it.increment(ec))
        out.push_back(U(it->path()));
    std::sort(out.begin(), out.end());
    return out;
}

static std::string env(const char* k) {
#ifdef _WIN32
    // _wgetenv keeps non-ASCII user names intact
    std::wstring wk(k, k + strlen(k));
    const wchar_t* v = _wgetenv(wk.c_str());
    if (!v) return "";
    return U(fs::path(v));
#else
    const char* v = std::getenv(k);
    return v ? v : "";
#endif
}

std::string TempDir() {
    std::error_code ec;
    auto p = fs::temp_directory_path(ec);
    return ec ? "." : U(p);
}

std::string HomeDir() {
#ifdef _WIN32
    return env("USERPROFILE");
#else
    return env("HOME");
#endif
}

std::string UserConfigDir() {
#ifdef _WIN32
    return env("APPDATA");
#else
    std::string x = env("XDG_CONFIG_HOME");
    if (!x.empty()) return x;
    return HomeDir() + "/.config";
#endif
}

std::string Abs(const std::string& p) {
    std::error_code ec;
    auto a = fs::absolute(P(p), ec);
    return ec ? p : U(a.lexically_normal());
}

}  // namespace fio
