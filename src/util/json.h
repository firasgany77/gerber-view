// Tiny JSON value / parser / writer (enough for settings.json).
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace json {

struct Value {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> obj;  // keeps key order

    const Value* Get(const std::string& key) const;  // exact key, then case-insensitive
};

// Parses text; returns false on a syntax error.
bool Parse(const std::string& text, Value& out);
// Quotes and escapes a string for JSON output.
std::string Quote(const std::string& s);

}  // namespace json
