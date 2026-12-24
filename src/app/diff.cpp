// Diff mode: compares two designs (e.g. two revisions of a board) layer by
// layer. Group 1 is drawn red at 100 %, group 2 yellow at 40 % on top, so
// copper that exists in both looks orange, only-red stays red and only-yellow
// is a dim yellow (olive / green).
#include <algorithm>
#include <map>
#include <set>

#include "../util/strutil.h"
#include "app.h"

namespace app {

const RGBA diffRed = RGBA(255, 0, 0, 255);
const RGBA diffYellow = RGBA(255, 255, 0, 255);

// ---- grouping ----

std::string Stem(const Layer& l) {
    const std::string& n = l.L->Name;
    return su::TrimSuffix(n, su::Ext(n));
}

static std::string sourceOf(const Layer& l) {
    const std::string& p = l.Path;
    size_t i = p.find('|');
    if (i != std::string::npos && i > 0) return p.substr(0, i);
    return su::DirName(p);
}

// Partitions layers by key; ok if there are exactly two keys.
static bool splitBy(const Layers& ls, const std::function<std::string(const Layer&)>& key, Layers& g1, Layers& g2) {
    std::vector<std::string> keys;
    std::map<std::string, Layers> m;
    for (auto& l : ls) {
        std::string k = key(*l);
        if (!m.count(k)) keys.push_back(k);
        m[k].push_back(l);
    }
    if (keys.size() != 2) return false;
    g1 = m[keys[0]];
    g2 = m[keys[1]];
    return true;
}

static bool isSep(char c) { return c == '-' || c == '_' || c == '.' || c == ' '; }

// Finds the name prefix (ending at a separator) shared by the largest set of
// layers that is not all of them.
bool PrefixSplit(const Layers& ls, Layers& in, Layers& out, std::string& prefix) {
    std::vector<std::string> names;
    for (auto& l : ls) names.push_back(su::ToLower(Stem(*l)));
    std::string best;
    size_t bestN = 0;
    std::set<std::string> seen;
    for (auto& n : names) {
        for (size_t i = 3; i < n.size(); i++) {
            if (!isSep(n[i])) continue;
            std::string p = n.substr(0, i + 1);
            if (seen.count(p)) continue;
            seen.insert(p);
            size_t c = 0;
            for (auto& o : names)
                if (su::HasPrefix(o, p)) c++;
            if (c >= 2 && c < names.size() && (c > bestN || (c == bestN && p.size() > best.size()))) {
                best = p;
                bestN = c;
            }
        }
    }
    if (best.empty()) return false;
    in.clear();
    out.clear();
    for (size_t i = 0; i < ls.size(); i++) (su::HasPrefix(names[i], best) ? in : out).push_back(ls[i]);
    prefix = best;
    return true;
}

std::string CommonPrefix(const Layers& ls) {
    if (ls.size() < 2) return "";
    std::string p = su::ToLower(Stem(*ls[0]));
    for (size_t i = 1; i < ls.size(); i++) {
        std::string s = su::ToLower(Stem(*ls[i]));
        while (!su::HasPrefix(s, p)) p.pop_back();
    }
    // cut back to a separator so we don't strip half a word
    while (!p.empty() && !isSep(p.back())) p.pop_back();
    return p;
}

static int countWord(const Layers& ls, const std::string& w) {
    int n = 0;
    for (auto& l : ls)
        if (su::Contains(su::ToLower(l->L->Name), w)) n++;
    return n;
}

// Decides which group is red: a group named "...waived..." or the one with a
// long common file-name prefix becomes yellow.
void OrderGroups(const Layers& g1, const Layers& g2, Layers& red, Layers& yellow) {
    int w1 = countWord(g1, "waive"), w2 = countWord(g2, "waive");
    int n1 = (int)g1.size(), n2 = (int)g2.size();
    if (w1 * 2 > n1 && w2 * 2 <= n2) {
        red = g2;
        yellow = g1;
        return;
    }
    if (w2 * 2 > n2 && w1 * 2 <= n1) {
        red = g1;
        yellow = g2;
        return;
    }
    size_t p1 = CommonPrefix(g1).size(), p2 = CommonPrefix(g2).size();
    if (p1 > p2) {
        red = g2;
        yellow = g1;
        return;
    }
    red = g1;
    yellow = g2;
}

// Works out which layers belong to which design.
bool App::detectGroups(Layers& red, Layers& yellow, std::string& how) {
    red.clear();
    yellow.clear();
    for (auto& l : layers) {
        if (l->Group == 1) red.push_back(l);
        else if (l->Group == 2) yellow.push_back(l);
    }
    if (!red.empty() && !yellow.empty()) {
        how = "groups you assigned";
        return true;
    }
    Layers g1, g2;
    if (splitBy(layers, sourceOf, g1, g2)) {
        OrderGroups(g1, g2, red, yellow);
        how = "files come from two different folders / zips";
        return true;
    }
    if (splitBy(layers, [](const Layer& l) { return std::to_string(l.batch); }, g1, g2)) {
        OrderGroups(g1, g2, red, yellow);
        how = "files were opened in two separate batches";
        return true;
    }
    std::string p;
    if (PrefixSplit(layers, g1, g2, p)) {
        OrderGroups(g1, g2, red, yellow);
        how = "file names starting with \"" + p + "\" form one design";
        return true;
    }
    red.clear();
    yellow.clear();
    return false;
}

void App::sortPairs() {
    std::map<Layer*, int> idx;
    for (size_t i = 0; i < layers.size(); i++) idx[layers[i].get()] = (int)i;
    std::stable_sort(pairs.begin(), pairs.end(),
                     [&](const DiffPair& a, const DiffPair& b) { return idx[a.Red.get()] < idx[b.Red.get()]; });
}

void App::applyDiffColors() {
    for (auto& l : layers) {
        if (!l->diffSaved) {
            l->savedColor = l->Color;
            l->savedOpacity = l->Opacity;
            l->diffSaved = true;
        }
        if (l->Group == 1) {
            l->Color = diffRed;
            l->Opacity = 1;
            l->Visible = true;
        } else if (l->Group == 2) {
            l->Color = diffYellow;
            l->Opacity = diffYellowOpacity;
            l->Visible = true;
        } else {
            l->Visible = false;
        }
    }
    diffMode = true;
    invalidate();
}

void App::exitDiff() {
    for (auto& l : layers) {
        if (l->diffSaved) {
            l->Color = l->savedColor;
            l->Opacity = l->savedOpacity;
            l->diffSaved = false;
        }
        l->Visible = true;
    }
    diffMode = false;
    diffCur = -1;
    hasDiffWin = false;
    if (tool == Tool::Diff) tool = Tool::Pan;
    showInfoDefault();
    invalidate();
}

void App::swapDiffGroups() {
    for (auto& l : layers) {
        if (l->Group == 1) l->Group = 2;
        else if (l->Group == 2) l->Group = 1;
    }
    for (auto& p : pairs) std::swap(p.Red, p.Yellow);
    sortPairs();
    applyDiffColors();
    showDiffInfo();
}

// Shows only one pair (d = +1 / -1); one step past either end shows all.
void App::stepPair(int d) {
    if (!diffMode || pairs.empty()) return;
    int n = (int)pairs.size();
    int st = (diffCur + 1 + d + n + 1) % (n + 1);  // 0 = all, 1..n = pair
    diffCur = st - 1;
    if (diffCur == -1) {
        for (auto& l : layers) l->Visible = l->Group != 0;
        setStatus("Diff: showing all pairs");
    } else {
        const DiffPair& p = pairs[diffCur];
        for (auto& l : layers) l->Visible = l == p.Red || l == p.Yellow;
        setStatus(su::Format("Pair %d/%d: %s (red) vs %s (yellow)", diffCur + 1, n, p.Red->L->Name.c_str(),
                             p.Yellow->L->Name.c_str()));
    }
    showDiffInfo();
}

// Assigns the selected layers to group g (1 red, 2 yellow).
void App::setGroup(int g) {
    Layers ls = movingLayers();
    for (auto& l : ls) l->Group = g;
    setStatus(su::Format("%d layer(s) set to the %s group. Press D to pair the two groups.", (int)ls.size(),
                         g == 1 ? "red" : g == 2 ? "yellow" : ""));
    if (diffMode) applyDiffColors();
}

// Manually pairs the active layer with another layer of the other group.
void App::pairWith(const LayerP& other) {
    LayerP l = activeLayer();
    if (!l || !other || l == other) return;
    LayerP r = l, y = other;
    if (l->Group == 2 || other->Group == 1) {
        r = other;
        y = l;
    }
    if (r->Group == 0) r->Group = 1;
    if (y->Group == 0) y->Group = 2;
    std::vector<DiffPair> keep;
    for (auto& p : pairs)
        if (p.Red != r && p.Yellow != y && p.Red != y && p.Yellow != r) keep.push_back(p);
    auto sc = pairScores({r}, {y}, checkRegion({r}, {y}));
    DiffPair np;
    np.Red = r;
    np.Yellow = y;
    np.Score = sc[0][0];
    np.Manual = true;
    keep.push_back(np);
    pairs = keep;
    sortPairs();
    if (diffMode) applyDiffColors();
    showDiffInfo();
    setStatus("Paired " + r->L->Name + " with " + y->L->Name);
}

void App::unpair() {
    LayerP l = activeLayer();
    std::vector<DiffPair> keep;
    for (auto& p : pairs)
        if (p.Red != l && p.Yellow != l) keep.push_back(p);
    pairs = keep;
    showDiffInfo();
}

// The layers of the other group for "Pair With".
std::vector<MenuItem> App::partnerMenu(const LayerP& l) {
    std::vector<MenuItem> items;
    LayerP cur = partner(l);
    for (size_t i = 0; i < layers.size(); i++) {
        const LayerP& o = layers[i];
        if (o == l || (l->Group != 0 && o->Group == l->Group)) continue;
        items.push_back(MenuItem::Item(o->L->Name, cmdPairBase + (int)i, cur == o));
        if (items.size() >= 90) break;
    }
    if (items.empty()) items.push_back(MenuItem::Item("(no other layers)", 0, false, true));
    return items;
}

LayerP App::partner(const LayerP& l) {
    for (auto& p : pairs) {
        if (p.Red == l) return p.Yellow;
        if (p.Yellow == l) return p.Red;
    }
    return nullptr;
}

std::string App::shortName(const LayerP& l) {
    Layers grp;
    for (auto& o : layers)
        if (o->Group == l->Group && l->Group != 0) grp.push_back(o);
    std::string p = CommonPrefix(grp);
    std::string s = l->L->Name;
    if (!p.empty() && s.size() > p.size() && su::ToLower(s.substr(0, p.size())) == p) s = s.substr(p.size());
    return s;
}

void App::showDiffInfo() {
    infoTitle = "Diff";
    infoMode = "diff";
    std::vector<InfoLine> lines;
    auto add = [&](const std::string& k, const std::string& v) { lines.push_back({k, v}); };
    int nr = 0, ny = 0;
    for (auto& l : layers) {
        if (l->Group == 1) nr++;
        else if (l->Group == 2) ny++;
    }
    std::string rd, yd;
    designLabels(rd, yd);
    lines.push_back({su::Format("Red %d layers  \xC2\xB7  Yellow %d layers (40%%)", nr, ny), "", true});
    add("Red (only)", rd);
    add("Green (only)", yd);
    if (!diffHow.empty()) lines.push_back({"Grouped because " + diffHow});
    if (diffPicking) {
        lines.push_back({"Step 1", "", true});
        lines.push_back({"Drag a rectangle where BOTH designs are present.", "", false, true});
        lines.push_back({"Layers are paired by their overlap in that area."});
        lines.push_back({"Esc cancels."});
        info = lines;
        invalidate();
        return;
    }
    if (pairRegion.W() > 0 && !pairRegion.IsEmpty())
        add("Checked in", pairRegionDesc + " (" + fmtLen(pairRegion.W()) + " \xC3\x97 " + fmtLen(pairRegion.H()) + ")");
    if (!pairs.empty()) {
        int low = 0;
        for (auto& p : pairs)
            if (p.Score < 0.5) low++;
        if (low * 2 > (int)pairs.size() && !diffPicking) {
            lines.push_back({"Most overlaps are low \xE2\x80\x93 the designs may not be", "", false, true});
            lines.push_back({"aligned. Use Align (L) on the yellow layers, then D.", "", false, true});
        }
    }
    lines.push_back(
        {su::Format("Pairs (%d)  \xE2\x80\x93  red \xE2\x86\x94 yellow, overlap", (int)pairs.size()), "", true});
    std::set<Layer*> paired;
    for (size_t i = 0; i < pairs.size(); i++) {
        const DiffPair& p = pairs[i];
        paired.insert(p.Red.get());
        paired.insert(p.Yellow.get());
        std::string k = shortName(p.Red);
        if ((int)i == diffCur) k = "\xE2\x86\x92 " + k;
        std::string tag;
        if (p.Manual) tag = "  (manual)";
        else if (p.Score < 0.5 && !p.NameMatch) tag = "  (check!)";
        else if (p.NameMatch) tag = "  +table";
        add(k, su::Format("\xE2\x86\x94 %s  %.0f%%%s", shortName(p.Yellow).c_str(), p.Score * 100, tag.c_str()));
    }
    std::vector<std::string> un;
    for (auto& l : layers)
        if (l->Group != 0 && !paired.count(l.get())) un.push_back(shortName(l));
    if (!un.empty()) {
        lines.push_back({su::Format("Unpaired (%d) \xE2\x80\x93 not compared", (int)un.size()), "", true});
        for (auto& s : un) lines.push_back({s, "", false, true});
    }
    if (diffBusy.load()) {
        lines.push_back({"Export", "", true});
        lines.push_back({su::Format("Rendering %d / %d \xE2\x80\xA6", diffDone.load(), diffTotal.load())});
    }
    lines.push_back({"How to", "", true});
    lines.push_back({"Drag a window on the board \xE2\x86\x92 choose a folder."});
    lines.push_back({"N / Shift+N: show one pair at a time."});
    lines.push_back({"Wrong pair? Right-click a layer \xE2\x80\xBA Pair With."});
    lines.push_back({su::Format("Output: %d px on the long side (Diff menu).", diffRes)});
    info = lines;
    invalidate();
}

}  // namespace app
