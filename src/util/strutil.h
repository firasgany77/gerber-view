// Small string helpers used across the code base (Go-strings-like semantics).
#pragma once
#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace su {

inline bool IsDigit(char c) { return c >= '0' && c <= '9'; }
inline bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; }
inline bool IsAlnum(char c) { return IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

inline std::string ToLower(std::string s) {
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}
inline std::string ToUpper(std::string s) {
    for (auto& c : s)
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    return s;
}
inline bool HasPrefix(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
inline bool HasSuffix(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}
inline bool Contains(const std::string& s, const std::string& sub) { return s.find(sub) != std::string::npos; }
inline bool ContainsChar(const std::string& s, char c) { return s.find(c) != std::string::npos; }
inline std::string TrimPrefix(const std::string& s, const std::string& p) { return HasPrefix(s, p) ? s.substr(p.size()) : s; }
inline std::string TrimSuffix(const std::string& s, const std::string& p) {
    return HasSuffix(s, p) ? s.substr(0, s.size() - p.size()) : s;
}
inline std::string TrimSpace(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && IsSpace(s[a])) a++;
    while (b > a && IsSpace(s[b - 1])) b--;
    return s.substr(a, b - a);
}
inline std::string Trim(const std::string& s, const std::string& cut) {
    size_t a = 0, b = s.size();
    while (a < b && cut.find(s[a]) != std::string::npos) a++;
    while (b > a && cut.find(s[b - 1]) != std::string::npos) b--;
    return s.substr(a, b - a);
}
inline std::string TrimLeft(const std::string& s, const std::string& cut) {
    size_t a = 0;
    while (a < s.size() && cut.find(s[a]) != std::string::npos) a++;
    return s.substr(a);
}
inline std::string TrimRight(const std::string& s, const std::string& cut) {
    size_t b = s.size();
    while (b > 0 && cut.find(s[b - 1]) != std::string::npos) b--;
    return s.substr(0, b);
}
// Split like Go strings.Split (empty input gives one empty element).
inline std::vector<std::string> Split(const std::string& s, const std::string& sep) {
    std::vector<std::string> out;
    if (sep.empty()) {
        for (char c : s) out.push_back(std::string(1, c));
        return out;
    }
    size_t i = 0;
    for (;;) {
        size_t k = s.find(sep, i);
        if (k == std::string::npos) {
            out.push_back(s.substr(i));
            break;
        }
        out.push_back(s.substr(i, k - i));
        i = k + sep.size();
    }
    return out;
}
inline std::vector<std::string> SplitN(const std::string& s, const std::string& sep, int n) {
    std::vector<std::string> out;
    size_t i = 0;
    while ((int)out.size() < n - 1) {
        size_t k = s.find(sep, i);
        if (k == std::string::npos) break;
        out.push_back(s.substr(i, k - i));
        i = k + sep.size();
    }
    out.push_back(s.substr(i));
    return out;
}
// Fields splits on runs of white space.
inline std::vector<std::string> Fields(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && IsSpace(s[i])) i++;
        size_t j = i;
        while (j < s.size() && !IsSpace(s[j])) j++;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}
template <class F>
std::vector<std::string> FieldsFunc(const std::string& s, F isSep) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && isSep(s[i])) i++;
        size_t j = i;
        while (j < s.size() && !isSep(s[j])) j++;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}
inline std::string Join(const std::vector<std::string>& v, const std::string& sep) {
    std::string r;
    for (size_t i = 0; i < v.size(); i++) {
        if (i) r += sep;
        r += v[i];
    }
    return r;
}
inline std::string ReplaceAll(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t i = 0;
    while ((i = s.find(from, i)) != std::string::npos) {
        s.replace(i, from.size(), to);
        i += to.size();
    }
    return s;
}
inline std::string Repeat(const std::string& s, int n) {
    std::string r;
    for (int i = 0; i < n; i++) r += s;
    return r;
}

// Strict float parse (whole string must be consumed); returns false on error.
inline bool ParseFloat(const std::string& s, double& out) {
    out = 0;
    if (s.empty()) return false;
    const char* b = s.c_str();
    char* e = nullptr;
    double v = std::strtod(b, &e);
    if (e != b + s.size()) return false;
    out = v;
    return true;
}
inline double Float(const std::string& s) {
    double v;
    ParseFloat(s, v);
    return v;
}
// Strict integer parse; returns false on error.
inline bool ParseInt(const std::string& s, long long& out) {
    out = 0;
    if (s.empty()) return false;
    size_t i = 0;
    bool neg = false;
    if (s[0] == '+' || s[0] == '-') {
        neg = s[0] == '-';
        i = 1;
    }
    if (i >= s.size()) return false;
    long long v = 0;
    for (; i < s.size(); i++) {
        if (!IsDigit(s[i])) return false;
        if (v > 922337203685477580LL) return false;
        v = v * 10 + (s[i] - '0');
    }
    out = neg ? -v : v;
    return true;
}
inline int Atoi(const std::string& s, bool* ok = nullptr) {
    long long v;
    bool r = ParseInt(s, v);
    if (ok) *ok = r;
    if (!r || v > 2147483647LL || v < -2147483647LL) {
        if (ok) *ok = false;
        return 0;
    }
    return (int)v;
}

inline std::string Format(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[512];
    va_list ap2;
    va_copy(ap2, ap);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::string r;
    if (n < 0) {
        va_end(ap2);
        return r;
    }
    if (n < (int)sizeof buf) {
        r.assign(buf, n);
    } else {
        r.resize(n + 1);
        std::vsnprintf(&r[0], n + 1, fmt, ap2);
        r.resize(n);
    }
    va_end(ap2);
    return r;
}

// Shortest round-trip representation, like Go's strconv.FormatFloat(v,'f',-1,64)
// for typical values.
inline std::string FmtG(double v) {
    char buf[64];
    for (int p = 1; p <= 17; p++) {
        std::snprintf(buf, sizeof buf, "%.*f", p, v);
        if (std::strtod(buf, nullptr) == v) break;
    }
    std::string s = buf;
    if (s.find('.') != std::string::npos) {
        s = TrimRight(s, "0");
        s = TrimRight(s, ".");
    }
    if (s == "-0") s = "0";
    return s;
}

// Base name / extension / dir of a path (accepts both / and \).
inline std::string BaseName(const std::string& p) {
    std::string s = TrimRight(p, "/\\");
    size_t k = s.find_last_of("/\\");
    if (k == std::string::npos) return s.empty() ? "." : s;
    return s.substr(k + 1);
}
inline std::string DirName(const std::string& p) {
    size_t k = p.find_last_of("/\\");
    if (k == std::string::npos) return ".";
    if (k == 0) return p.substr(0, 1);
    return p.substr(0, k);
}
inline std::string Ext(const std::string& p) {
    std::string b = BaseName(p);
    size_t k = b.find_last_of('.');
    if (k == std::string::npos) return "";
    return b.substr(k);
}
inline std::string PathJoin(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
#ifdef _WIN32
    const char sep = '\\';
#else
    const char sep = '/';
#endif
    if (a.back() == '/' || a.back() == '\\') return a + b;
    return a + sep + b;
}

// Number of UTF-8 code points.
inline size_t RuneCount(const std::string& s) {
    size_t n = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) n++;
    return n;
}
// Decode UTF-8 into code points (invalid bytes map to U+FFFD).
inline std::vector<uint32_t> Runes(const std::string& s) {
    std::vector<uint32_t> out;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = s[i];
        uint32_t cp;
        int n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c >> 5) == 6) { cp = c & 0x1F; n = 2; }
        else if ((c >> 4) == 14) { cp = c & 0x0F; n = 3; }
        else if ((c >> 3) == 30) { cp = c & 0x07; n = 4; }
        else { out.push_back(0xFFFD); i++; continue; }
        if (i + n > s.size()) { out.push_back(0xFFFD); break; }
        for (int k = 1; k < n; k++) cp = (cp << 6) | (s[i + k] & 0x3F);
        out.push_back(cp);
        i += n;
    }
    return out;
}
inline std::string EncodeRune(uint32_t cp) {
    std::string r;
    if (cp < 0x80) r += char(cp);
    else if (cp < 0x800) { r += char(0xC0 | (cp >> 6)); r += char(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { r += char(0xE0 | (cp >> 12)); r += char(0x80 | ((cp >> 6) & 0x3F)); r += char(0x80 | (cp & 0x3F)); }
    else { r += char(0xF0 | (cp >> 18)); r += char(0x80 | ((cp >> 12) & 0x3F)); r += char(0x80 | ((cp >> 6) & 0x3F)); r += char(0x80 | (cp & 0x3F)); }
    return r;
}
inline std::string FromRunes(const std::vector<uint32_t>& r, size_t a, size_t b) {
    std::string s;
    for (size_t i = a; i < b && i < r.size(); i++) s += EncodeRune(r[i]);
    return s;
}

}  // namespace su
