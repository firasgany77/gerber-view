// Automatic layer pairing: overlap score inside a check area, name hints,
// the layer-name table, and a Hungarian assignment.
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <thread>

#include "../util/strutil.h"
#include "app.h"

namespace app {

// ---- starting a comparison ----

// Groups the layers; autoPair pairs immediately using the area where both
// designs overlap, otherwise the user drags the pairing area first.
void App::startDiff(bool autoPairNow) {
    if (diffBusy.load()) {
        host->Message(AppName, "A diff export is still running \xE2\x80\x93 please wait for it to finish.");
        return;
    }
    if (layers.size() < 2) {
        host->Message(AppName, "Load the layers of both designs first (both folders, both zips, or one folder that "
                               "contains both).");
        return;
    }
    Layers red, yellow;
    std::string how;
    if (!detectGroups(red, yellow, how)) {
        host->Message(std::string(AppName) + " \xE2\x80\x93 Diff",
                      "Could not tell the two designs apart automatically.\n\n"
                      "Select the layers of one design in the layer list (Shift+click a range) and use Diff \xE2\x80\xBA "
                      "Selected Layers Are Red, then select the other design's layers and use Diff \xE2\x80\xBA Selected "
                      "Layers Are Yellow.");
        return;
    }
    bool wasDiff = diffMode;
    pairRegion = BBox(0, 0, 0, 0);
    diffPicking = false;
    for (auto& l : layers) l->Group = 0;
    for (auto& l : red) l->Group = 1;
    for (auto& l : yellow) l->Group = 2;
    diffHow = how;
    diffCur = -1;
    applyDiffColors();  // colour first, so the overlap is visible while choosing
    invalidate();

    if (autoPairNow) {
        tool = Tool::Diff;
        runPairing(checkRegion(red, yellow), "area where both designs overlap");
        return;
    }
    if (host->Confirm("Diff \xE2\x80\x93 step 1 of 2: layer pairing",
                      "Drag a rectangle around the area for layer pairing.\n\nBoth designs must be present (and "
                      "aligned) in that area.")) {
        tool = Tool::Diff;
        diffPicking = true;
        hasDiffWin = false;
        showDiffInfo();
        setStatus("Diff step 1/2: drag a rectangle around the area for layer pairing \xC2\xB7 Esc cancels");
    } else if (!wasDiff) {
        exitDiff();
    }
}

// Tells the user to select the diff-merge (export) area.
void App::askExportArea() {
    int low = 0;
    for (auto& p : pairs)
        if (p.Score < 0.5 && !p.Manual && !p.NameMatch) low++;
    std::string text = su::Format("%d layer pairs found.", (int)pairs.size());
    if (low > 0) text += su::Format(" %d need checking (see Info panel).", low);
    text += "\n\nNow drag a rectangle around the area to diff-merge.";
    if (!diffAskFolder) text += "\n\nResults go to: " + effectiveDiffDir();
    if (host->Confirm("Diff \xE2\x80\x93 step 2 of 2: diff-merge area", text)) {
        tool = Tool::Diff;
        diffPicking = false;
        setStatus("Diff step 2/2: drag a rectangle around the area to diff-merge \xC2\xB7 N = step through pairs");
    }
}

// Called when the overlap-check rectangle has been dragged.
void App::regionPicked(Pt w0, Pt w1) {
    diffPicking = false;
    BBox b;
    b.Add(w0);
    b.Add(w1);
    runPairing(b, "area you selected");
    if (!pairs.empty()) askExportArea();
}

Layers App::groupLayers(int g) {
    Layers out;
    for (auto& l : layers)
        if (l->Group == g) out.push_back(l);
    return out;
}

// Pairs the two groups using only the given board area.
void App::runPairing(const BBox& region, const std::string& desc) {
    Layers red = groupLayers(1), yellow = groupLayers(2);
    if (region.IsEmpty() || region.W() <= 0 || region.H() <= 0) {
        host->Message(std::string(AppName) + " \xE2\x80\x93 Diff",
                      "The two designs do not overlap at all.\n\nAlign them first (select the layers of one design, "
                      "press L, click a pad, then the matching pad), then press D again.");
        return;
    }
    host->SetCursor(Cursor::Wait);
    // pairs fixed by hand survive a re-run
    std::vector<DiffPair> manual;
    std::set<Layer*> taken;
    for (auto& p : pairs) {
        if (p.Manual && p.Red->Group == 1 && p.Yellow->Group == 2) {
            manual.push_back(p);
            taken.insert(p.Red.get());
            taken.insert(p.Yellow.get());
        }
    }
    Layers fr, fy;
    for (auto& l : red)
        if (!taken.count(l.get())) fr.push_back(l);
    for (auto& l : yellow)
        if (!taken.count(l.get())) fy.push_back(l);
    pairRegion = region;
    pairRegionDesc = desc;
    auto ap = autoPair(fr, fy, region);
    pairs = manual;
    pairs.insert(pairs.end(), ap.begin(), ap.end());
    sortPairs();
    tool = Tool::Diff;
    showDiffInfo();
    setStatus(su::Format("Diff: %d pairs (checked in the %s, %s \xC3\x97 %s). Now drag a window to export, or N to "
                         "step through pairs.",
                         (int)pairs.size(), desc.c_str(), fmtLen(region.W()).c_str(), fmtLen(region.H()).c_str()));
    updateCursor();
}

// The area covered by both groups (aligned positions).
BBox App::checkRegion(const Layers& red, const Layers& yellow) {
    if (!pairRegion.IsEmpty() && pairRegion.W() > 0) return pairRegion;
    BBox br, by;
    for (auto& l : red) br.AddBox(l->L->Box.Offset(l->Offset));
    for (auto& l : yellow) by.AddBox(l->L->Box.Offset(l->Offset));
    if (br.IsEmpty() || by.IsEmpty()) return BBox();
    BBox b(std::max(br.MinX, by.MinX), std::max(br.MinY, by.MinY), std::min(br.MaxX, by.MaxX),
           std::min(br.MaxY, by.MaxY));
    if (b.MinX >= b.MaxX || b.MinY >= b.MaxY) return BBox();
    return b;
}

// ---- overlap measure ----

namespace {

struct Bitmask {
    std::vector<uint64_t> on, nearby;  // pixel set / pixel set dilated by the tolerance
    long count = 0;
};

const int simLong = 1000;  // pixels on the long side of the check area

std::vector<uint64_t> pack(const std::vector<uint8_t>& b) {
    std::vector<uint64_t> p((b.size() + 63) / 64, 0);
    for (size_t i = 0; i < b.size(); i++)
        if (b[i]) p[i >> 6] |= uint64_t(1) << (i & 63);
    return p;
}

// Grows the set by r pixels (square structuring element, separable).
std::vector<uint8_t> dilate(const std::vector<uint8_t>& m, int w, int h, int r) {
    const int kFar = 1 << 30;
    std::vector<uint8_t> tmp(m.size(), 0), out(m.size(), 0);
    for (int y = 0; y < h; y++) {
        int dist = kFar;
        for (int x = 0; x < w; x++) {
            if (m[(size_t)y * w + x]) dist = 0;
            else if (dist < kFar) dist++;
            if (dist <= r) tmp[(size_t)y * w + x] = 1;
        }
        dist = kFar;
        for (int x = w - 1; x >= 0; x--) {
            if (m[(size_t)y * w + x]) dist = 0;
            else if (dist < kFar) dist++;
            if (dist <= r) tmp[(size_t)y * w + x] = 1;
        }
    }
    for (int x = 0; x < w; x++) {
        int dist = kFar;
        for (int y = 0; y < h; y++) {
            if (tmp[(size_t)y * w + x]) dist = 0;
            else if (dist < kFar) dist++;
            if (dist <= r) out[(size_t)y * w + x] = 1;
        }
        dist = kFar;
        for (int y = h - 1; y >= 0; y--) {
            if (tmp[(size_t)y * w + x]) dist = 0;
            else if (dist < kFar) dist++;
            if (dist <= r) out[(size_t)y * w + x] = 1;
        }
    }
    return out;
}

int popcount64(uint64_t v) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_popcountll(v);
#else
    v = v - ((v >> 1) & 0x5555555555555555ULL);
    v = (v & 0x3333333333333333ULL) + ((v >> 2) & 0x3333333333333333ULL);
    v = (v + (v >> 4)) & 0x0F0F0F0F0F0F0F0FULL;
    return (int)((v * 0x0101010101010101ULL) >> 56);
#endif
}

long andCount(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b) {
    long n = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); i++) n += popcount64(a[i] & b[i]);
    return n;
}

// Rasterises layers inside region (with their alignment offsets).
std::vector<Bitmask> layerBitmasks(const Layers& ls, const BBox& region) {
    double ppm = simLong / std::max(std::max(region.W(), region.H()), 1e-3);
    int w = std::max(8, (int)std::ceil(region.W() * ppm));
    int h = std::max(8, (int)std::ceil(region.H() * ppm));
    Pt c = region.Center();
    render::View v;
    v.CX = c.X;
    v.CY = c.Y;
    v.PPM = ppm;
    v.W = w;
    v.H = h;
    // tolerance: 2 px, but at least ~0.05 mm so small misalignment is forgiven
    int r = std::max(2, (int)std::ceil(0.05 * ppm));
    std::vector<Bitmask> out(ls.size());
    std::atomic<size_t> next{0};
    auto worker = [&]() {
        for (;;) {
            size_t i = next.fetch_add(1);
            if (i >= ls.size()) return;
            try {
                std::vector<uint8_t> cov;
                render::LayerCoverage(*ls[i]->L, LayerView(v, *ls[i]), false, cov);
                std::vector<uint8_t> on(cov.size(), 0);
                long n = 0;
                for (size_t k = 0; k < cov.size(); k++) {
                    if (cov[k] >= 110) {
                        on[k] = 1;
                        n++;
                    }
                }
                out[i].on = pack(on);
                out[i].nearby = pack(dilate(on, w, h, r));
                out[i].count = n;
            } catch (...) {
            }
        }
    };
    int nw = std::max(1, std::min(4, (int)ls.size()));
    std::vector<std::thread> th;
    for (int i = 1; i < nw; i++) th.emplace_back(worker);
    worker();
    for (auto& t : th) t.join();
    return out;
}

// Tolerant, symmetric overlap: the share of red artwork that lies on (or within
// the tolerance of) yellow artwork and vice versa, combined as their harmonic
// mean (F1). Identical layers score ~1; different layer types score low.
double matchScore(const Bitmask& a, const Bitmask& b) {
    if (a.count == 0 || b.count == 0) return 0;
    double p = double(andCount(a.on, b.nearby)) / a.count;
    double r = double(andCount(b.on, a.nearby)) / b.count;
    if (p + r == 0) return 0;
    return 2 * p * r / (p + r);
}

}  // namespace

// The overlap score matrix [red][yellow] inside region.
std::vector<std::vector<double>> App::pairScores(const Layers& red, const Layers& yellow, const BBox& region) {
    std::vector<std::vector<double>> sc(red.size(), std::vector<double>(yellow.size(), 0.0));
    if (region.IsEmpty()) return sc;
    Layers all = red;
    all.insert(all.end(), yellow.begin(), yellow.end());
    auto masks = layerBitmasks(all, region);
    for (size_t i = 0; i < red.size(); i++)
        for (size_t j = 0; j < yellow.size(); j++) sc[i][j] = matchScore(masks[i], masks[red.size() + j]);
    return sc;
}

// ---- name hints ----

static const std::vector<std::vector<std::string>> nameAliases = {
    {"drl", "drill", "drd", "ncdrill", "nc", "drillfile", "thruholeplated", "pth", "plated"},
    {"box", "outline", "dim", "board", "boardoutline", "boardgeom", "profile", "edge", "edgecuts", "gko"},
};

static std::string extOf(const std::string& n) {
    size_t i = n.rfind('.');
    if (i != std::string::npos && i > 0 && n.size() - i <= 6) return n.substr(i);
    return "";
}

// Letters / digits as in Go's unicode.IsLetter / IsDigit (ASCII exact, other
// scripts approximated: any non-ASCII code point outside common punctuation).
static bool isWordRune(uint32_t r) {
    if (r < 0x80) return (r >= 'a' && r <= 'z') || (r >= 'A' && r <= 'Z') || (r >= '0' && r <= '9');
    if (r == 0xD7 || r == 0xF7) return false;
    if (r < 0xC0) return r == 0xAA || r == 0xB5 || r == 0xBA;
    if (r >= 0x2000 && r <= 0x2BFF) return false;  // punctuation, arrows, symbols
    if (r >= 0x3000 && r <= 0x303F) return false;
    if (r >= 0xFE30 && r <= 0xFE4F) return false;
    if (r >= 0xFF00 && r <= 0xFF0F) return false;
    return true;
}

// Splits a file name (group prefix removed) into lower-case words:
// "cc_CS" -> [cc cs ccs], "VPC..._Waived_SMCS.art" -> [smcs].
std::vector<std::string> NameParts(const std::string& name, const std::string& prefix) {
    std::string s = su::ToLower(su::TrimSuffix(name, extOf(name)));
    s = su::TrimPrefix(s, prefix);
    auto runes = su::Runes(s);
    std::vector<std::string> out;
    std::string cur;
    for (uint32_t r : runes) {
        if (isWordRune(r)) {
            cur += su::EncodeRune(r);
        } else if (!cur.empty()) {
            if (cur != "waived" && cur != "art" && cur != "gbr") out.push_back(cur);
            cur.clear();
        }
    }
    if (!cur.empty() && cur != "waived" && cur != "art" && cur != "gbr") out.push_back(cur);
    if (out.size() > 1) out.push_back(su::Join(out, ""));
    return out;
}

static int aliasOf(const std::string& s) {
    for (size_t k = 0; k < nameAliases.size(); k++)
        for (auto& x : nameAliases[k])
            if (s == x) return (int)k;
    return -1;
}

// How strongly the two names suggest the same layer.
double NameHint(const std::vector<std::string>& pa, const std::vector<std::string>& pb) {
    double best = 0;
    for (auto& x : pa) {
        for (auto& y : pb) {
            if (x == y && x.size() >= 2) best = std::max(best, 0.3);
            else if (x == y) best = std::max(best, 0.1);
            else if (aliasOf(x) >= 0 && aliasOf(x) == aliasOf(y)) best = std::max(best, 0.25);
        }
    }
    return best;
}

// ---- assignment ----

// Matches red and yellow layers one-to-one, maximising the total overlap score
// (plus small name / layer-kind hints) with the Hungarian method.
std::vector<DiffPair> App::autoPair(const Layers& red, const Layers& yellow, const BBox& region) {
    if (red.empty() || yellow.empty()) return {};
    auto ov = pairScores(red, yellow, region);
    std::string pr = CommonPrefix(red), py = CommonPrefix(yellow);
    size_t n = std::max(red.size(), yellow.size());
    std::vector<std::vector<double>> w(n, std::vector<double>(n, 0.0));  // padded rows/cols are 0
    std::vector<std::vector<bool>> names(red.size(), std::vector<bool>(yellow.size(), false));
    std::vector<std::vector<bool>> inTable(red.size(), std::vector<bool>(yellow.size(), false));
    // one design with short names (cc, cs, wc...) and the other with artwork
    // names (..._CS.art, ..._PS.art...): use the layer-name table
    auto lm = layerMap();
    auto keys = ShortOnlyKeys(lm);
    bool rs = ShortStyle(red, pr, keys), ys = ShortStyle(yellow, py, keys);
    bool useTable = rs != ys;
    for (size_t i = 0; i < red.size(); i++) {
        auto ra = NameParts(red[i]->L->Name, pr);
        for (size_t j = 0; j < yellow.size(); j++) {
            double s = ov[i][j];
            auto ya = NameParts(yellow[j]->L->Name, py);
            double h = 0;
            if (useTable) {
                bool tm, listed;
                if (rs) {
                    tm = TableMatch(lm, ra, ya, yellow[j]->L->IsDrill);
                    listed = ListedIn(lm, ra);
                } else {
                    tm = TableMatch(lm, ya, ra, red[i]->L->IsDrill);
                    listed = ListedIn(lm, ya);
                }
                inTable[i][j] = listed;
                if (tm) h = 0.8;  // the table decides; overlap only breaks ties (e.g. mc vs mcpx)
                else if (listed) h = -1;  // listed layers only pair with what the table says
            } else {
                h = NameHint(ra, ya);
            }
            names[i][j] = h >= 0.25;
            s += h;
            if (red[i]->L->IsDrill != yellow[j]->L->IsDrill) s -= 0.6;
            else if (red[i]->L->IsDrill) s += 0.1;
            w[i][j] = s;
        }
    }
    auto assign = HungarianMax(w);
    std::vector<DiffPair> out;
    for (size_t i = 0; i < assign.size(); i++) {
        int j = assign[i];
        if (i >= red.size() || j < 0 || j >= (int)yellow.size()) continue;
        // reject pairs with neither a real overlap nor a name hint; with the
        // table in use, a layer it does not map stays unpaired (not compared)
        if (ov[i][j] < 0.15 && !names[i][j]) continue;
        if (useTable && !names[i][j] && (inTable[i][j] || ov[i][j] < 0.6)) continue;
        DiffPair p;
        p.Red = red[i];
        p.Yellow = yellow[j];
        p.Score = ov[i][j];
        p.NameMatch = names[i][j];
        out.push_back(p);
    }
    return out;
}

// Solves the square assignment problem maximising the sum of w (classic O(n^3)
// Hungarian method). Returns assign[row] = column.
std::vector<int> HungarianMax(const std::vector<std::vector<double>>& w) {
    int n = (int)w.size();
    const double inf = std::numeric_limits<double>::max() / 4;
    double maxW = 0;
    for (auto& row : w)
        for (double v : row) maxW = std::max(maxW, v);
    auto cost = [&](int i, int j) { return maxW - w[i - 1][j - 1]; };
    std::vector<double> u(n + 1, 0), v(n + 1, 0);
    std::vector<int> p(n + 1, 0), way(n + 1, 0);
    for (int i = 1; i <= n; i++) {
        p[0] = i;
        int j0 = 0;
        std::vector<double> minv(n + 1, inf);
        std::vector<bool> used(n + 1, false);
        for (;;) {
            used[j0] = true;
            int i0 = p[j0], j1 = 0;
            double delta = inf;
            for (int j = 1; j <= n; j++) {
                if (used[j]) continue;
                double cur = cost(i0, j) - u[i0] - v[j];
                if (cur < minv[j]) {
                    minv[j] = cur;
                    way[j] = j0;
                }
                if (minv[j] < delta) {
                    delta = minv[j];
                    j1 = j;
                }
            }
            for (int j = 0; j <= n; j++) {
                if (used[j]) {
                    u[p[j]] += delta;
                    v[j] -= delta;
                } else {
                    minv[j] -= delta;
                }
            }
            j0 = j1;
            if (p[j0] == 0) break;
        }
        for (;;) {
            int j1 = way[j0];
            p[j0] = p[j1];
            j0 = j1;
            if (j0 == 0) break;
        }
    }
    std::vector<int> assign(n, -1);
    for (int j = 1; j <= n; j++)
        if (p[j] > 0) assign[p[j] - 1] = j - 1;
    return assign;
}

}  // namespace app
