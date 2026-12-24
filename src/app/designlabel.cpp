// Design labels name the two compared designs in legends, file names and
// reports ("red = only in VPC0243"). A VPC number is preferred.
#include <algorithm>
#include <map>
#include <set>

#include "../util/strutil.h"
#include "app.h"

namespace app {

// All "VPC<digits>" occurrences, like the regex (?i)\bVPC[-_ ]?(\d{3,6}).
std::vector<std::string> VpcIn(const std::string& s) {
    std::vector<std::string> out;
    std::string l = su::ToLower(s);
    size_t i = 0;
    while ((i = l.find("vpc", i)) != std::string::npos) {
        bool boundary = i == 0 || !(su::IsAlnum(l[i - 1]) || l[i - 1] == '_');
        size_t j = i + 3;
        if (boundary) {
            size_t k = j;
            if (k < l.size() && (l[k] == '-' || l[k] == '_' || l[k] == ' ')) k++;
            size_t d = k;
            while (d < l.size() && su::IsDigit(l[d]) && d - k < 6) d++;
            if (d - k < 3 && k != j) {  // retry without the optional separator
                k = j;
                d = k;
                while (d < l.size() && su::IsDigit(l[d]) && d - k < 6) d++;
            }
            if (d - k >= 3) {
                out.push_back("VPC" + l.substr(k, d - k));
                i = d;
                continue;
            }
        }
        i = j;
    }
    return out;
}

// The VPC number found in most of the layers' file names (in at least half of them).
std::string MajorityVPC(const Layers& ls) {
    std::map<std::string, int> count;
    for (auto& l : ls) {
        std::set<std::string> seen;
        for (auto& v : VpcIn(l->L->Name))
            if (seen.insert(v).second) count[v]++;
    }
    std::string best;
    int bestN = 0;
    for (auto& kv : count) {  // sorted: ties go to the smaller string
        if (kv.second > bestN) {
            best = kv.first;
            bestN = kv.second;
        }
    }
    if (bestN * 2 >= (int)ls.size() && bestN > 0) return best;
    return "";
}

// VPC numbers in the folder / zip names the layers come from.
static std::vector<std::string> folderVPCs(const Layers& ls) {
    std::set<std::string> seen;
    for (auto& l : ls) {
        std::string p = l->Path;
        size_t i = p.find('|');
        if (i != std::string::npos && i > 0) p = p.substr(0, i) + "/" + p.substr(i + 1);
        // look at the last three path elements (file excluded)
        std::string dir = su::DirName(p);
        for (int k = 0; k < 3 && !dir.empty() && dir != su::DirName(dir); k++) {
            for (auto& v : VpcIn(su::BaseName(dir))) seen.insert(v);
            dir = su::DirName(dir);
        }
    }
    return std::vector<std::string>(seen.begin(), seen.end());
}

static std::string trimSeps(const std::string& s) { return su::Trim(s, "-_. "); }

// CommonPrefix but keeping the original letter case.
std::string CommonPrefixCase(const Layers& ls) {
    std::string p = CommonPrefix(ls);
    if (p.empty() || ls.empty()) return "";
    const std::string& n = ls[0]->L->Name;
    if (p.size() <= n.size() && su::ToLower(n.substr(0, p.size())) == p) return n.substr(0, p.size());
    return p;
}

// Short names for the red and the yellow design.
void App::designLabels(std::string& r, std::string& y) {
    Layers red = groupLayers(1), yel = groupLayers(2);
    r = MajorityVPC(red);
    y = MajorityVPC(yel);
    // a group without a VPC number in its file names: try the folder names
    if (r.empty() || y.empty()) {
        auto fr = folderVPCs(red), fy = folderVPCs(yel);
        auto pick = [](const std::vector<std::string>& cands, const std::string& other) {
            std::vector<std::string> left;
            for (auto& c : cands)
                if (c != other) left.push_back(c);
            return left.size() == 1 ? left[0] : std::string();
        };
        if (r.empty()) r = pick(fr, y);
        if (y.empty()) y = pick(fy, r);
    }
    // still nothing (or both the same): use the common file-name prefix
    if (r.empty() || r == y) {
        std::string p = trimSeps(CommonPrefixCase(red));
        if (p.size() >= 3) r = p;
    }
    if (y.empty() || y == r) {
        std::string p = trimSeps(CommonPrefixCase(yel));
        if (p.size() >= 3) y = p;
    }
    if (r.empty() || r == y) r = "red design";
    if (y.empty() || y == r) y = "green design";
}

}  // namespace app
