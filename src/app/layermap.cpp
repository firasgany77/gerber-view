// Layer-name table: short layer names used by the Gerber output on one side
// (cc, cs, wc, mc, ...) and the Allegro artwork names on the other side
// (..._CS.art, ..._PS.art, ..._SSCS.art, ...). "*drill" means any drill file.
// It can be extended in settings.json ("layer_name_map").
#include <algorithm>

#include "../util/strutil.h"
#include "app.h"

namespace app {

using LayerMapT = std::map<std::string, std::vector<std::string>>;

static const LayerMapT& defaultLayerMap() {
    static const LayerMapT m = {
        {"drl", {"*drill"}}, {"wc", {"sscs"}}, {"mcpx", {"smcs"}}, {"mc", {"smcs"}},  {"cc", {"cs"}},
        {"l2", {"l2"}},      {"l3", {"l3"}},   {"l4", {"l4"}},     {"l5", {"l5"}},    {"l6", {"l6"}},
        {"l7", {"l7"}},      {"cs", {"ps"}},   {"ms", {"smps"}},   {"mspx", {"smps"}}, {"ws", {"ssps"}},
        {"pasb", {"spps"}},  {"past", {"spcs"}},
    };
    return m;
}

// The active table (defaults plus entries from settings).
LayerMapT App::layerMap() {
    LayerMapT m = defaultLayerMap();
    for (auto& kv : extraLayerMap) {
        std::string k = su::ToLower(su::TrimSpace(kv.first));
        if (k.empty()) continue;
        std::vector<std::string> codes;
        for (auto& c : su::Split(kv.second, ",")) {
            std::string t = su::ToLower(su::TrimSpace(c));
            if (!t.empty()) codes.push_back(t);
        }
        if (!codes.empty()) m[k] = codes;
    }
    return m;
}

// Short names that are not also artwork codes; they tell which group uses the short naming.
std::set<std::string> ShortOnlyKeys(const LayerMapT& m) {
    std::set<std::string> codes, out;
    for (auto& kv : m)
        for (auto& c : kv.second) codes.insert(c);
    for (auto& kv : m)
        if (!codes.count(kv.first)) out.insert(kv.first);
    return out;
}

static bool hasPart(const std::vector<std::string>& parts, const std::string& s) {
    return std::find(parts.begin(), parts.end(), s) != parts.end();
}

// Whether a group mostly uses the short names (cc, wc, mc...).
bool ShortStyle(const Layers& ls, const std::string& prefix, const std::set<std::string>& keys) {
    int n = 0;
    for (auto& l : ls) {
        for (auto& p : NameParts(l->L->Name, prefix)) {
            if (keys.count(p)) {
                n++;
                break;
            }
        }
    }
    return n >= 2 && n * 10 >= (int)ls.size() * 3;
}

// Does the short-named layer map to the artwork layer?
bool TableMatch(const LayerMapT& m, const std::vector<std::string>& shortN, const std::vector<std::string>& longN,
                bool longIsDrill) {
    // try the most specific keys first (mcpx before mc)
    std::vector<std::string> keys;
    for (auto& p : shortN)
        if (m.count(p)) keys.push_back(p);
    std::stable_sort(keys.begin(), keys.end(), [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
    for (auto& k : keys) {
        for (auto& code : m.at(k)) {
            if (code == "*drill") {
                if (longIsDrill) return true;
                continue;
            }
            if (hasPart(longN, code)) return true;
        }
        return false;  // the most specific key decides
    }
    return false;
}

// Whether a short-name layer appears in the table.
bool ListedIn(const LayerMapT& m, const std::vector<std::string>& shortN) {
    for (auto& p : shortN)
        if (m.count(p)) return true;
    return false;
}

void App::showLayerMap() {
    auto m = layerMap();
    // group short names by their target, in a natural order
    const char* order[] = {"drl", "wc", "mcpx", "mc", "cc", "l2", "l3", "l4", "l5",
                           "l6",  "l7", "cs",   "ms", "mspx", "ws", "pasb", "past"};
    std::set<std::string> seen;
    std::vector<std::string> keys;
    for (auto k : order) {
        if (m.count(k)) {
            keys.push_back(k);
            seen.insert(k);
        }
    }
    for (auto& kv : m)  // std::map: already sorted
        if (!seen.count(kv.first)) keys.push_back(kv.first);
    std::vector<InfoLine> lines = {{"Short name  \xE2\x86\x92  artwork layer", "", true}};
    for (auto& k : keys) {
        std::vector<std::string> v;
        for (auto& c : m[k]) v.push_back(c == "*drill" ? "drill file" : su::ToUpper(c) + ".art");
        lines.push_back({k, su::Join(v, ", ")});
    }
    lines.push_back({"How it is used", "", true});
    lines.push_back({"Used when one design has short names and the"});
    lines.push_back({"other ..._XXXX.art names. Listed layers pair only"});
    lines.push_back({"as the table says; overlap breaks ties (mc/mcpx)."});
    lines.push_back({"Layers left without a partner are not compared."});
    lines.push_back({"Add entries in settings.json, \"layer_name_map\":"});
    lines.push_back({"  {\"gnd\": \"l2\", \"drl\": \"*drill\"}"});
    lines.push_back({"Settings file", SettingsPath()});
    infoTitle = "Layer name table";
    infoMode = "layermap";
    infoTop = 0;
    info = lines;
    invalidate();
}

}  // namespace app
