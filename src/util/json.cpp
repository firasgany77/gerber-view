#include "json.h"

#include <cstdlib>

#include "strutil.h"

namespace json {

const Value* Value::Get(const std::string& key) const {
    for (auto& kv : obj)
        if (kv.first == key) return &kv.second;
    std::string lk = su::ToLower(key);
    for (auto& kv : obj)
        if (su::ToLower(kv.first) == lk) return &kv.second;
    return nullptr;
}

namespace {

struct P {
    const std::string& s;
    size_t i = 0;
    int depth = 0;
    explicit P(const std::string& t) : s(t) {}

    void ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) i++;
    }
    bool lit(const char* w) {
        size_t n = std::char_traits<char>::length(w);
        if (s.compare(i, n, w) != 0) return false;
        i += n;
        return true;
    }
    static void put(std::string& o, uint32_t cp) { o += su::EncodeRune(cp); }
    bool hex4(uint32_t& v) {
        if (i + 4 > s.size()) return false;
        v = 0;
        for (int k = 0; k < 4; k++) {
            char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        return true;
    }
    bool str(std::string& o) {
        if (i >= s.size() || s[i] != '"') return false;
        i++;
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c != '\\') {
                o += c;
                continue;
            }
            if (i >= s.size()) return false;
            char e = s[i++];
            switch (e) {
                case '"': o += '"'; break;
                case '\\': o += '\\'; break;
                case '/': o += '/'; break;
                case 'b': o += '\b'; break;
                case 'f': o += '\f'; break;
                case 'n': o += '\n'; break;
                case 'r': o += '\r'; break;
                case 't': o += '\t'; break;
                case 'u': {
                    uint32_t v;
                    if (!hex4(v)) return false;
                    if (v >= 0xD800 && v < 0xDC00 && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        i += 2;
                        uint32_t lo;
                        if (!hex4(lo)) return false;
                        v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    put(o, v);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool value(Value& v) {
        if (++depth > 200) return false;
        ws();
        if (i >= s.size()) return false;
        char c = s[i];
        bool ok = true;
        if (c == '{') {
            v.type = Value::Object;
            i++;
            ws();
            if (i < s.size() && s[i] == '}') {
                i++;
            } else {
                for (;;) {
                    ws();
                    std::string k;
                    if (!str(k)) return false;
                    ws();
                    if (i >= s.size() || s[i] != ':') return false;
                    i++;
                    Value e;
                    if (!value(e)) return false;
                    v.obj.push_back({k, std::move(e)});
                    ws();
                    if (i < s.size() && s[i] == ',') {
                        i++;
                        continue;
                    }
                    if (i < s.size() && s[i] == '}') {
                        i++;
                        break;
                    }
                    return false;
                }
            }
        } else if (c == '[') {
            v.type = Value::Array;
            i++;
            ws();
            if (i < s.size() && s[i] == ']') {
                i++;
            } else {
                for (;;) {
                    Value e;
                    if (!value(e)) return false;
                    v.arr.push_back(std::move(e));
                    ws();
                    if (i < s.size() && s[i] == ',') {
                        i++;
                        continue;
                    }
                    if (i < s.size() && s[i] == ']') {
                        i++;
                        break;
                    }
                    return false;
                }
            }
        } else if (c == '"') {
            v.type = Value::String;
            ok = str(v.str);
        } else if (lit("true")) {
            v.type = Value::Bool;
            v.b = true;
        } else if (lit("false")) {
            v.type = Value::Bool;
        } else if (lit("null")) {
            v.type = Value::Null;
        } else {
            const char* b = s.c_str() + i;
            char* e = nullptr;
            v.num = std::strtod(b, &e);
            if (e == b) return false;
            v.type = Value::Number;
            i += e - b;
        }
        depth--;
        return ok;
    }
};

}  // namespace

bool Parse(const std::string& text, Value& out) {
    P p(text);
    out = Value();
    if (!p.value(out)) return false;
    p.ws();
    return p.i == text.size();
}

std::string Quote(const std::string& s) {
    std::string r = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': r += "\\\""; break;
            case '\\': r += "\\\\"; break;
            case '\n': r += "\\n"; break;
            case '\r': r += "\\r"; break;
            case '\t': r += "\\t"; break;
            case '<': r += "\\u003c"; break;
            case '>': r += "\\u003e"; break;
            case '&': r += "\\u0026"; break;
            default:
                if (c < 0x20) r += su::Format("\\u%04x", c);
                else r += (char)c;
        }
    }
    return r + "\"";
}

}  // namespace json
