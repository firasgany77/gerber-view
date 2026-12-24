// File type sniffing and layer classification.
#include <regex>

#include "../util/strutil.h"
#include "layer.h"

namespace gerber {

namespace {

// (?m)^T\d+  /  (?m)^[XY][+-]?\d  /  D0?[123]\*  — hand-written for speed.
bool lineStartTool(const std::string& s) {
    for (size_t i = 0; i + 1 < s.size(); i++)
        if ((i == 0 || s[i - 1] == '\n') && s[i] == 'T' && su::IsDigit(s[i + 1])) return true;
    return false;
}
bool lineStartXY(const std::string& s) {
    for (size_t i = 0; i + 1 < s.size(); i++) {
        if (!(i == 0 || s[i - 1] == '\n') || (s[i] != 'X' && s[i] != 'Y')) continue;
        size_t j = i + 1;
        if (s[j] == '+' || s[j] == '-') j++;
        if (j < s.size() && su::IsDigit(s[j])) return true;
    }
    return false;
}
bool gerberOp(const std::string& s) {
    for (size_t i = 0; i + 2 < s.size(); i++) {
        if (s[i] != 'D') continue;
        size_t j = i + 1;
        if (s[j] == '0') j++;
        if (j + 1 < s.size() && s[j] >= '1' && s[j] <= '3' && s[j + 1] == '*') return true;
    }
    return false;
}

}  // namespace

FileKind Sniff(const std::string& data) {
    std::string head = su::TrimRight(data, std::string("\0 \r\n\t", 5));
    if (head.size() > 256 * 1024) head.resize(256 * 1024);
    size_t k = head.find('\0');
    if (k != std::string::npos && k < 4096) return FileKind::Unknown;  // binary
    if (su::Contains(head, "%FS") || su::Contains(head, "%MO") || su::Contains(head, "%AD")) return FileKind::Gerber;
    if (su::Contains(head, "M48") && lineStartTool(head)) return FileKind::Drill;
    if (lineStartTool(head) && lineStartXY(head)) return FileKind::Drill;
    if (gerberOp(head) && su::ContainsChar(head, '*')) return FileKind::Gerber;
    return FileKind::Unknown;
}

const char* LayerTypeShort(LayerType t) {
    static const char* names[] = {"",         "Top Cu",   "Inner Cu",  "Bot Cu",    "Top Mask", "Bot Mask", "Top Silk",
                                  "Bot Silk", "Top Paste", "Bot Paste", "Outline", "Drill",    "Mech"};
    return names[(int)t];
}

int Class::Order() const {
    switch (Type) {
        case LayerType::Drill: return 1000;
        case LayerType::Outline: return 990;
        case LayerType::Mech: return 980;
        case LayerType::TopSilk: return 900;
        case LayerType::TopMask: return 890;
        case LayerType::TopPaste: return 880;
        case LayerType::TopCopper: return 800;
        case LayerType::Inner: return 700 - Inner;
        case LayerType::BottomCopper: return 300;
        case LayerType::BottomPaste: return 220;
        case LayerType::BottomMask: return 210;
        case LayerType::BottomSilk: return 200;
        default: return 500;
    }
}

// Whether s (lower case) contains one of the words as a whole token
// (separated by non-alphanumerics), e.g. "..._drl+gh".
bool HasToken(const std::string& s, const std::vector<std::string>& words) {
    auto tok = su::FieldsFunc(s, [](char r) { return !((r >= 'a' && r <= 'z') || (r >= '0' && r <= '9')); });
    for (auto& t : tok)
        for (auto& w : words)
            if (t == w) return true;
    return false;
}

static bool classifyFF(const std::string& ff, Class& out) {
    if (ff.empty()) return false;
    auto parts = su::Split(ff, ",");
    std::string side = parts.size() > 1 ? su::ToLower(parts.back()) : "";
    bool top = su::HasPrefix(side, "top"), bot = su::HasPrefix(side, "bot");
    std::string p0 = su::ToLower(parts[0]);
    if (p0 == "copper") {
        if (parts.size() >= 3) {
            int n = su::Atoi(su::TrimPrefix(su::ToUpper(parts[1]), "L"));
            std::string s = su::ToLower(parts[2]);
            if (su::HasPrefix(s, "top")) out = {LayerType::TopCopper, 0};
            else if (su::HasPrefix(s, "bot")) out = {LayerType::BottomCopper, 0};
            else out = {LayerType::Inner, n};
            return true;
        }
    } else if (p0 == "soldermask") {
        if (top) { out = {LayerType::TopMask, 0}; return true; }
        if (bot) { out = {LayerType::BottomMask, 0}; return true; }
    } else if (p0 == "legend") {
        if (top) { out = {LayerType::TopSilk, 0}; return true; }
        if (bot) { out = {LayerType::BottomSilk, 0}; return true; }
    } else if (p0 == "paste") {
        if (top) { out = {LayerType::TopPaste, 0}; return true; }
        if (bot) { out = {LayerType::BottomPaste, 0}; return true; }
    } else if (p0 == "profile") {
        out = {LayerType::Outline, 0};
        return true;
    } else if (p0 == "plated" || p0 == "nonplated") {
        out = {LayerType::Drill, 0};
        return true;
    } else if (p0 == "assemblydrawing" || p0 == "fabricationdrawing" || p0 == "drillmap" || p0 == "other" ||
               p0 == "keep-out" || p0 == "component") {
        out = {LayerType::Mech, 0};
        return true;
    }
    return false;
}

static Class classifyName(const std::string& name) {
    std::string base = su::ToLower(su::BaseName(name));
    std::string dotExt = su::Ext(base);
    std::string ext = su::TrimPrefix(dotExt, ".");
    std::string stem = base.substr(0, base.size() - dotExt.size());
    auto is = [&](std::initializer_list<const char*> l) {
        for (auto e : l)
            if (ext == e) return true;
        return false;
    };
    if (is({"gtl", "cmp", "top"})) return {LayerType::TopCopper, 0};
    if (is({"gbl", "sol", "bot"})) return {LayerType::BottomCopper, 0};
    if (is({"gts", "stc", "smt", "tsm"})) return {LayerType::TopMask, 0};
    if (is({"gbs", "sts", "smb", "bsm"})) return {LayerType::BottomMask, 0};
    if (is({"gto", "plc", "sst", "slk"})) return {LayerType::TopSilk, 0};
    if (is({"gbo", "pls", "ssb", "bsk"})) return {LayerType::BottomSilk, 0};
    if (is({"gtp", "crc", "spt", "tsp"})) return {LayerType::TopPaste, 0};
    if (is({"gbp", "crs", "spb", "bsp"})) return {LayerType::BottomPaste, 0};
    if (is({"gko", "gml", "gm", "gm1", "dim", "out", "oln", "bor", "mil", "gbr_outline"})) return {LayerType::Outline, 0};
    if (is({"drl", "drd", "xln", "exc", "ncd", "tap", "nc"})) return {LayerType::Drill, 0};
    if (ext.size() >= 2 && ext[0] == 'g' && su::IsDigit(ext.back())) {
        if (su::HasPrefix(ext, "gm")) return {LayerType::Mech, 0};
        return {LayerType::Inner, su::Atoi(su::TrimLeft(ext.substr(1), "pl"))};
    }

    std::string s = stem;
    for (auto& c : s)
        if (c == '-' || c == '.' || c == ' ') c = '_';
    auto has = [&](std::initializer_list<const char*> words) {
        for (auto w : words)
            if (su::Contains(s, w)) return true;
        return false;
    };
    bool isBot = has({"b_", "bot", "back", "_bt", "solder_side", "sec"});
    // KiCad style first
    if (has({"f_cu"})) return {LayerType::TopCopper, 0};
    if (has({"b_cu"})) return {LayerType::BottomCopper, 0};
    if (has({"edge_cuts", "outline", "profile", "board_dim", "boarddim", "dimension", "contour", "edge"}))
        return {LayerType::Outline, 0};
    if (has({"drill", "npth", "pth", "ncdrill"}) || HasToken(s, {"drl", "drd", "np", "thruhole"}))
        return {LayerType::Drill, 0};
    if (has({"silk", "legend", "overlay", "sst", "ssb", "_ss"}))
        return {isBot ? LayerType::BottomSilk : LayerType::TopSilk, 0};
    if (has({"paste", "cream", "stencil", "sp_", "pmt", "pmb"}))
        return {isBot ? LayerType::BottomPaste : LayerType::TopPaste, 0};
    if (has({"mask", "smt", "smb", "soldermask", "resist", "stop"}))
        return {isBot ? LayerType::BottomMask : LayerType::TopMask, 0};
    if (has({"fab", "assy", "assembly", "mech", "drawing", "note", "courtyard", "crtyd", "user", "dwg"}))
        return {LayerType::Mech, 0};
    static const std::regex reInnerNum(R"((?:in|inner|l|layer|g|gp|gl)_?(\d{1,2}))");
    std::smatch m;
    if (std::regex_search(s, m, reInnerNum) && has({"in", "inner", "_l", "layer", "gnd", "pwr", "sig", "_cu"})) {
        int n = su::Atoi(m[1].str());
        if (n > 0) return {LayerType::Inner, n};
    }
    if (has({"inner", "gnd", "ground", "pwr", "power", "vcc", "plane", "sig", "in1", "in2", "in3", "in4"}))
        return {LayerType::Inner, 0};
    if (stem == "top" || (has({"top", "f_", "front", "comp", "l1_", "_l1"}) && !has({"l10", "l11", "l12"})))
        return {LayerType::TopCopper, 0};
    if (stem == "bottom" || stem == "bot" || has({"bottom", "b_", "back"})) return {LayerType::BottomCopper, 0};
    return {LayerType::Unknown, 0};
}

Class Classify(const Layer& l) {
    if (l.IsDrill) return {LayerType::Drill, 0};
    Class c;
    if (classifyFF(l.FileFunction, c)) return c;
    return classifyName(l.Name);
}

}  // namespace gerber
