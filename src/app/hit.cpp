// Hit testing, query, snapping, the Align tool and the info panel views.
#include <algorithm>
#include <cmath>
#include <limits>

#include "../util/strutil.h"
#include "app.h"

namespace app {

using gerber::Kind;
using gerber::ShapeType;

// ---- geometry tests ----

static double distSeg(Pt p, Pt a, Pt b) {
    Pt d = b - a;
    double l2 = d.X * d.X + d.Y * d.Y;
    if (l2 == 0) return p.Dist(a);
    double t = ((p.X - a.X) * d.X + (p.Y - a.Y) * d.Y) / l2;
    t = std::max(0.0, std::min(1.0, t));
    return p.Dist({a.X + t * d.X, a.Y + t * d.Y});
}

static bool inSweep(double a, double a0, double sw) {
    if (std::fabs(sw) >= 2 * gerber::kPi - 1e-9) return true;
    double d = a - a0;
    if (sw < 0) {
        d = -d;
        sw = -sw;
    }
    d = std::fmod(d, 2 * gerber::kPi);
    if (d < 0) d += 2 * gerber::kPi;
    return d <= sw;
}

static double distArc(Pt p, const gerber::Seg& s) {
    double ang = std::atan2(p.Y - s.C.Y, p.X - s.C.X);
    if (inSweep(ang, s.A0, s.Sweep)) return std::fabs(p.Dist(s.C) - s.R);
    return std::min(p.Dist(s.P0), p.Dist(s.P1));
}

static bool pointInPoly(Pt p, const std::vector<Pt>& pts) {
    int wn = 0;
    size_t n = pts.size();
    for (size_t i = 0; i < n; i++) {
        Pt a = pts[i], b = pts[(i + 1) % n];
        double c = (b.X - a.X) * (p.Y - a.Y) - (p.X - a.X) * (b.Y - a.Y);
        if (a.Y <= p.Y) {
            if (b.Y > p.Y && c > 0) wn++;
        } else if (b.Y <= p.Y && c < 0) {
            wn--;
        }
    }
    return wn != 0;
}

bool ShapeHit(const gerber::Shape& s, Pt p, double tol) {
    switch (s.Type()) {
        case ShapeType::Circle: {
            auto& v = static_cast<const gerber::Circle&>(s);
            return p.Dist(v.C) <= v.R + tol;
        }
        case ShapeType::Polygon: {
            auto& v = static_cast<const gerber::Polygon&>(s);
            if (pointInPoly(p, v.Pts)) return true;
            for (size_t i = 0; i < v.Pts.size(); i++)
                if (distSeg(p, v.Pts[i], v.Pts[(i + 1) % v.Pts.size()]) <= tol) return true;
            return false;
        }
        case ShapeType::Stroke: {
            auto& v = static_cast<const gerber::Stroke&>(s);
            for (auto& sg : v.Segs) {
                double d = sg.Arc ? distArc(p, sg) : distSeg(p, sg.P0, sg.P1);
                if (d <= v.W / 2 + tol) return true;
            }
            return false;
        }
        case ShapeType::Sweep: {
            auto& v = static_cast<const gerber::Sweep&>(s);
            BBox ab;
            for (auto& q : v.Ap) ab.Add(q);
            double hw = std::max(ab.W(), ab.H()) / 2;
            for (auto& sg : v.Segs) {
                double d = sg.Arc ? distArc(p, sg) : distSeg(p, sg.P0, sg.P1);
                if (d <= hw + tol) return true;
            }
            return false;
        }
        case ShapeType::Composite: {
            auto& v = static_cast<const gerber::Composite&>(s);
            for (auto& it : v.Items)
                if (it.Dark && ShapeHit(*it.shape, p - it.Off, tol)) return true;
            return false;
        }
    }
    return false;
}

// ---- query ----

void App::query(int x, int y) {
    Pt p = toWorld(x, y);
    double tol = 2.5 / ppm;
    // clicking the same spot again cycles through overlapping objects
    if (hits.size() > 1 && hitAt.Dist(p) < 3 / ppm) {
        hitIdx = (hitIdx + 1) % (int)hits.size();
        selectHit();
        return;
    }
    hits.clear();
    hitIdx = 0;
    hitAt = p;
    Layers order = drawOrder();
    for (int li = (int)order.size() - 1; li >= 0; li--) {
        const LayerP& l = order[li];
        std::vector<HitRef> layerHits;
        Pt lp = p - l->Offset;  // point in the layer's own file coordinates
        for (auto& pr : l->L->Prims) {
            const BBox& b = pr.Box;
            if (lp.X < b.MinX - tol || lp.X > b.MaxX + tol || lp.Y < b.MinY - tol || lp.Y > b.MaxY + tol) continue;
            if (ShapeHit(*pr.shape, lp - pr.Off, tol)) layerHits.push_back({l, l->L, &pr, b.W() * b.H()});
        }
        // smaller objects first (a pad on top of a pour is what you meant)
        std::stable_sort(layerHits.begin(), layerHits.end(),
                         [](const HitRef& a, const HitRef& b) { return a.area < b.area; });
        hits.insert(hits.end(), layerHits.begin(), layerHits.end());
    }
    if (hits.empty()) {
        clearSelection();
        infoTitle = "Query";
        info = {{"Nothing here", ""}, {"Position", fmtXY(p)}};
        infoMode = "query";
        infoTop = 0;
        invalidate();
        return;
    }
    selectHit();
}

void App::selectHit() {
    selected = hits[hitIdx];
    hasSelected = true;
    for (size_t i = 0; i < layers.size(); i++) {
        if (layers[i] == selected.layer) {
            active = (int)i;
            ensureRowVisible((int)i);
        }
    }
    showPrimInfo();
    invalidate();
}

void App::clearSelection() {
    hasSelected = false;
    selected = HitRef();
    hits.clear();
    hlPrim = nullptr;
    hlData.reset();
}

// ---- snapping & measuring ----

Pt App::measurePoint(int x, int y, Mods m) {
    return snapPoint(x, y, m, [](const Layer*) { return true; });
}

// The cursor position snapped to an object centre on the visible layers accepted by filter:
//   - cursor over an object: the centre of the smallest such object (a pad wins over the pour it sits on);
//   - otherwise the nearest object centre within ~12 px.
// Ctrl snaps to corners / track ends / arc centres instead, Shift disables snapping.
Pt App::snapPoint(int x, int y, Mods m, const LayerFilter& filter) {
    Pt p = toWorld(x, y);
    hasSnap = false;
    snapLayer = nullptr;
    snapPrim = nullptr;
    if (!snap || (m & ModShift)) return p;
    if (m & ModCtrl) return snapVertices(p, filter);
    double tol = px(12) / ppm;
    double hitTol = 1.0 / ppm;
    const double maxObj = 30.0;  // mm: larger objects (pours, outlines) are never "the pad under the cursor"

    // 1) object under the cursor -> its centre
    const gerber::Prim* under = nullptr;
    Layer* underL = nullptr;
    double underArea = std::numeric_limits<double>::infinity();
    // 2) otherwise the nearest centre
    double best = tol;
    Pt bp;
    Layer* bl = nullptr;
    const gerber::Prim* bpr = nullptr;
    for (auto& lp_ : layers) {
        Layer* l = lp_.get();
        if (!l->Visible || !filter(l)) continue;
        Pt lp = p - l->Offset;
        for (auto& pr : l->L->Prims) {
            const BBox& b = pr.Box;
            if (lp.X < b.MinX - tol || lp.X > b.MaxX + tol || lp.Y < b.MinY - tol || lp.Y > b.MaxY + tol) continue;
            bool smallObj = b.W() <= maxObj && b.H() <= maxObj;
            if (smallObj && b.Contains(lp)) {
                double area = std::max(b.W() * b.H(), 1e-9);
                if (area < underArea && ShapeHit(*pr.shape, lp - pr.Off, hitTol)) {
                    under = &pr;
                    underL = l;
                    underArea = area;
                }
            }
            Pt c = PrimCenter(pr, lp);
            double d = c.Dist(lp);
            if (d < best) {
                best = d;
                bp = c + l->Offset;
                bl = l;
                bpr = &pr;
            }
        }
    }
    if (under) {
        Pt c = PrimCenter(*under, p - underL->Offset) + underL->Offset;
        hasSnap = true;
        snapPt = c;
        snapLayer = underL;
        snapPrim = under;
        return c;
    }
    if (bl) {
        hasSnap = true;
        snapPt = bp;
        snapLayer = bl;
        snapPrim = bpr;
        return bp;
    }
    return p;
}

// Reference click of the Align tool: among the objects around the cursor pick
// the one whose size best matches the pad picked first (so the matching pad
// wins over silk lines, mask/paste openings of other sizes, text, vias...).
Pt App::snapMatching(int x, int y, Mods m, const LayerFilter& filter) {
    double Wp = alignFromW, Hp = alignFromH;
    if (!snap || (m & (ModShift | ModCtrl)) || Wp <= 0 || Hp <= 0) return snapPoint(x, y, m, filter);
    Pt p = toWorld(x, y);
    double R = std::max(px(12) / ppm, 0.75 * std::max(Wp, Hp));
    const double eps = 0.02;
    auto sizeErr = [&](double w, double h) {
        return std::fabs(std::log((w + eps) / (Wp + eps))) + std::fabs(std::log((h + eps) / (Hp + eps)));
    };
    const double maxErr = 2 * std::log(1.6);  // up to 60 % bigger / smaller in each direction
    double best = std::numeric_limits<double>::infinity();
    Pt bp;
    Layer* bl = nullptr;
    const gerber::Prim* bpr = nullptr;
    for (auto& lp_ : layers) {
        Layer* l = lp_.get();
        if (!l->Visible || !filter(l)) continue;
        Pt lp = p - l->Offset;
        for (auto& pr : l->L->Prims) {
            const BBox& b = pr.Box;
            if (lp.X < b.MinX - R || lp.X > b.MaxX + R || lp.Y < b.MinY - R || lp.Y > b.MaxY + R) continue;
            double se = sizeErr(b.W(), b.H());
            if (se > maxErr) continue;
            Pt c = PrimCenter(pr, lp);
            double d = c.Dist(lp);
            if (d > R) continue;
            double score = se + 0.5 * d / R;
            if (b.Contains(lp)) score -= 0.25;  // the cursor is on it
            if (score < best) {
                best = score;
                bp = c + l->Offset;
                bl = l;
                bpr = &pr;
            }
        }
    }
    if (!bl) return snapPoint(x, y, m, filter);
    hasSnap = true;
    snapPt = bp;
    snapLayer = bl;
    snapPrim = bpr;
    return bp;
}

static Pt segsCenter(const std::vector<gerber::Seg>& segs, Pt off, Pt nearPt) {
    if (segs.empty()) return off;
    Pt first = segs.front().P0, last = segs.back().P1;
    // a closed outline (e.g. a pad drawn as a ring of lines): centre of its box
    if (segs.size() > 1 && first.Dist(last) < 1e-6) {
        BBox b;
        for (auto& s : segs) {
            b.Add(s.P0);
            b.Add(s.P1);
        }
        return b.Center() + off;
    }
    // otherwise the midpoint of the segment closest to the cursor
    double bestD = std::numeric_limits<double>::infinity();
    Pt c;
    for (auto& sg : segs) {
        Pt m = (sg.Arc && std::fabs(sg.Sweep) > 2 * gerber::kPi - 0.1) ? sg.C : sg.PointAt(0.5);
        m = m + off;
        double d = m.Dist(nearPt);
        if (d < bestD) {
            bestD = d;
            c = m;
        }
    }
    return c;
}

// The natural centre of an object (layer coordinates); near picks the segment of a multi-segment track.
Pt PrimCenter(const gerber::Prim& pr, Pt nearPt) {
    if (pr.kind == Kind::Flash || pr.kind == Kind::Drill) {
        if (pr.shape->Type() == ShapeType::Circle) return static_cast<const gerber::Circle&>(*pr.shape).C + pr.Off;
        return pr.Off;  // flash point = pad centre as defined in the CAD tool
    }
    switch (pr.shape->Type()) {
        case ShapeType::Polygon: return PolyCentroid(static_cast<const gerber::Polygon&>(*pr.shape).Pts) + pr.Off;
        case ShapeType::Circle: return static_cast<const gerber::Circle&>(*pr.shape).C + pr.Off;
        case ShapeType::Stroke: return segsCenter(static_cast<const gerber::Stroke&>(*pr.shape).Segs, pr.Off, nearPt);
        case ShapeType::Sweep: return segsCenter(static_cast<const gerber::Sweep&>(*pr.shape).Segs, pr.Off, nearPt);
        default: return pr.Box.Center();
    }
}

// Snaps to corners, track ends and arc centres (Ctrl held).
Pt App::snapVertices(Pt p, const LayerFilter& filter) {
    double tol = px(12) / ppm;
    double best = tol;
    Pt bp;
    Layer* bl = nullptr;
    for (auto& lp_ : layers) {
        Layer* l = lp_.get();
        if (!l->Visible || !filter(l)) continue;
        Pt lp = p - l->Offset;
        auto consider = [&](Pt q) {
            double d = q.Dist(lp);
            if (d < best) {
                best = d;
                bp = q + l->Offset;
                bl = l;
            }
        };
        for (auto& pr : l->L->Prims) {
            const BBox& b = pr.Box;
            if (lp.X < b.MinX - tol || lp.X > b.MaxX + tol || lp.Y < b.MinY - tol || lp.Y > b.MaxY + tol) continue;
            switch (pr.shape->Type()) {
                case ShapeType::Stroke:
                    for (auto& s : static_cast<const gerber::Stroke&>(*pr.shape).Segs) {
                        consider(s.P0 + pr.Off);
                        consider(s.P1 + pr.Off);
                        if (s.Arc) consider(s.C + pr.Off);
                    }
                    break;
                case ShapeType::Sweep:
                    for (auto& s : static_cast<const gerber::Sweep&>(*pr.shape).Segs) {
                        consider(s.P0 + pr.Off);
                        consider(s.P1 + pr.Off);
                    }
                    break;
                case ShapeType::Polygon:
                    for (auto& q : static_cast<const gerber::Polygon&>(*pr.shape).Pts) consider(q + pr.Off);
                    break;
                default: consider(PrimCenter(pr, lp));
            }
        }
    }
    if (bl) {
        hasSnap = true;
        snapPt = bp;
        snapLayer = bl;
        return bp;
    }
    return p;
}

// Area centroid of a polygon (bbox centre if degenerate).
Pt PolyCentroid(const std::vector<Pt>& pts) {
    double a = 0, cx = 0, cy = 0;
    size_t n = pts.size();
    for (size_t i = 0; i < n; i++) {
        Pt p = pts[i], q = pts[(i + 1) % n];
        double c = p.X * q.Y - q.X * p.Y;
        a += c;
        cx += (p.X + q.X) * c;
        cy += (p.Y + q.Y) * c;
    }
    if (std::fabs(a) < 1e-12) {
        BBox b;
        for (auto& p : pts) b.Add(p);
        return b.Center();
    }
    return {cx / (3 * a), cy / (3 * a)};
}

// ---- alignment ----

// The selected layers (or the active one).
Layers App::movingLayers() {
    Layers out;
    for (auto& l : layers)
        if (l->Sel) out.push_back(l);
    if (out.empty())
        if (LayerP l = activeLayer()) out.push_back(l);
    return out;
}

std::string LayerNames(const Layers& ls) {
    std::vector<std::string> n;
    for (size_t i = 0; i < ls.size(); i++) {
        if (i == 4) {
            n.push_back(su::Format("+%d more", (int)ls.size() - 4));
            break;
        }
        n.push_back(ls[i]->L->Name);
    }
    return su::Join(n, ", ");
}

void App::startAlign() {
    alignRestore();
    tool = Tool::Align;
    alignStage = 0;
    alignMove = movingLayers();
    measuring = false;
    alignDrillMove.reset();
    alignDrillRef.reset();
    // drill-to-drill mode: show only the drill layer of each design
    std::set<Layer*> moving;
    for (auto& l : alignMove) moving.insert(l.get());
    Layers others;
    for (auto& l : layers)
        if (!moving.count(l.get())) others.push_back(l);
    LayerP dm = PickDrill(alignMove), dr = PickDrill(others);
    if (dm && dr) {
        alignDrillMove = dm;
        alignDrillRef = dr;
        alignSaved.clear();
        alignSavedOn = true;
        for (auto& l : layers) {
            alignSaved[l.get()] = SavedLook{l->Visible, l->Color, l->Opacity};
            l->Visible = l == dm || l == dr;
        }
        dm->Color = Rgb(255, 70, 60);
        dm->Opacity = 1;
        dr->Color = Rgb(60, 170, 255);
        dr->Opacity = 0.85;
        setStatus("Align 1/2: click a via on the RED drill layer (" + dm->L->Name + ")");
    } else if (!alignMove.empty() && !others.empty()) {
        std::string which = dm ? "the other (unselected) layers" : "the selected layers";
        host->Message(std::string(AppName) + " \xE2\x80\x93 Align",
                      "No drill layer found in " + which +
                          ".\n\nAlign will use all layers instead (click a pad, then the matching pad).\n\n"
                          "A layer counts as drill when it is an Excellon file or its name contains drl, drill, drd, "
                          "np, npth or pth.");
        setStatus("Align: no drill layer in " + which + " \xE2\x80\x93 using all layers (pad to pad)");
    }
    showAlignInfo(nullptr);
    invalidate();
}

// Puts back the layer visibility / colours changed by drill mode.
void App::alignRestore() {
    if (!alignSavedOn) return;
    for (auto& l : layers) {
        auto it = alignSaved.find(l.get());
        if (it != alignSaved.end()) {
            l->Visible = it->second.visible;
            l->Color = it->second.color;
            l->Opacity = it->second.opacity;
        }
    }
    alignSaved.clear();
    alignSavedOn = false;
    alignDrillMove.reset();
    alignDrillRef.reset();
    invalidate();
}

// The main drill layer of a group (the one with most holes).
LayerP PickDrill(const Layers& ls) {
    LayerP best;
    long bestN = -1;
    for (auto& l : ls) {
        if (!IsDrillLayer(*l)) continue;
        long n = (long)l->L->Prims.size();
        if (n > bestN) {
            best = l;
            bestN = n;
        }
    }
    return best;
}

// Excellon file, Gerber drill drawing (X2 Plated/NonPlated), or a name with a
// drill word (drl, drill, drd, np, npth, pth, ncdrill).
bool IsDrillLayer(const Layer& l) {
    if (l.L->IsDrill || l.Class.Type == gerber::LayerType::Drill) return true;
    std::string ff = su::ToLower(l.L->FileFunction);
    if (su::HasPrefix(ff, "plated") || su::HasPrefix(ff, "nonplated")) return true;
    for (auto& p : NameParts(l.L->Name, "")) {
        if (p == "drl" || p == "drill" || p == "drd" || p == "ncdrill" || p == "np" || p == "npth" || p == "pth" ||
            p == "thruholeplated")
            return true;
    }
    return false;
}

// The layers snapping may use in the given step.
LayerFilter App::alignFilter(int stage) {
    if (alignDrillMove && alignDrillRef) {
        Layer* target = stage == 0 ? alignDrillMove.get() : alignDrillRef.get();
        return [target](const Layer* l) { return l == target; };
    }
    std::set<const Layer*> moving;
    for (auto& l : alignMove) moving.insert(l.get());
    return [moving, stage](const Layer* l) { return (moving.count(l) > 0) == (stage == 0); };
}

void App::alignClick(int x, int y, Mods m) {
    if (alignMove.empty()) {
        alignMove = movingLayers();
        if (alignMove.empty()) return;
    }
    bool drill = alignDrillMove != nullptr;
    if (alignStage == 0) {
        Pt p = snapPoint(x, y, m, alignFilter(0));
        if (!hasSnap && snap && !(m & ModShift)) {
            setStatus(drill ? "Align 1/2: no via of the red drill layer near the cursor \xE2\x80\x93 zoom in, or hold "
                              "Shift for a free point"
                            : "Align: no pad of the layer(s) being moved near the cursor \xE2\x80\x93 zoom in, or "
                              "hold Shift to use a free point");
            return;
        }
        alignFrom = p;
        alignFromW = alignFromH = 0;
        if (snapPrim) {
            alignFromW = snapPrim->Box.W();
            alignFromH = snapPrim->Box.H();
        }
        alignStage = 1;
        if (drill)
            setStatus("Align 2/2: click the SAME via on the BLUE drill layer (" + alignDrillRef->L->Name +
                      ") \xC2\xB7 Esc cancels");
        showAlignInfo(nullptr);
        invalidate();
        return;
    }
    Pt to = snapMatching(x, y, m, alignFilter(1));
    if (!hasSnap && snap && !(m & ModShift)) {
        setStatus(drill ? "Align 2/2: no via of the blue drill layer near the cursor \xE2\x80\x93 zoom in, or hold "
                          "Shift for a free point"
                        : "Align: no pad of a reference layer near the cursor \xE2\x80\x93 zoom in, or hold Shift to "
                          "use a free point");
        return;
    }
    Pt d = to - alignFrom;
    shiftLayers(alignMove, d);
    alignStage = 0;
    if (drill) {
        // done: show all layers again, back to panning
        alignRestore();
        tool = Tool::Pan;
    }
    showAlignInfo(&d);
    setStatus(su::Format("Aligned: moved %d layer(s) by \xCE\x94X %s, \xCE\x94Y %s  \xC2\xB7  Ctrl+Z to undo \xC2\xB7 L to "
                         "align again",
                         (int)alignMove.size(), fmtLen(d.X).c_str(), fmtLen(d.Y).c_str()));
}

// Adds d to the offset of ls, recording an undo step.
void App::shiftLayers(const Layers& ls, Pt d) {
    if (ls.empty()) return;
    std::map<Layer*, Pt> prev;
    for (auto& l : ls) {
        prev[l.get()] = l->Offset;
        l->Offset = l->Offset + d;
    }
    alignUndo.push_back(prev);
    if (alignUndo.size() > 100) alignUndo.erase(alignUndo.begin());
    hlPrim = nullptr;
    invalidate();
}

void App::undoAlign() {
    if (alignUndo.empty()) {
        setStatus("Nothing to undo");
        return;
    }
    auto prev = alignUndo.back();
    alignUndo.pop_back();
    for (auto& l : layers) {  // only touch layers that are still loaded
        auto it = prev.find(l.get());
        if (it != prev.end()) l->Offset = it->second;
    }
    hlPrim = nullptr;
    setStatus("Alignment undone");
    refreshInfo();
}

void App::resetOffsets(const Layers& ls) {
    Layers moved;
    for (auto& l : ls)
        if (l->Offset != Pt()) moved.push_back(l);
    if (moved.empty()) return;
    std::map<Layer*, Pt> prev;
    for (auto& l : moved) {
        prev[l.get()] = l->Offset;
        l->Offset = Pt();
    }
    alignUndo.push_back(prev);
    hlPrim = nullptr;
    setStatus(su::Format("Offset reset on %d layer(s) \xC2\xB7 Ctrl+Z to undo", (int)moved.size()));
    refreshInfo();
}

// Moves the selected layers by a screen-pixel step (respects mirror/rotation).
void App::nudge(int dx, int dy) {
    Layers ls = movingLayers();
    Rect c = canvasRect();
    Pt d = toWorld(c.X0 + dx, c.Y0 + dy) - toWorld(c.X0, c.Y0);
    // merge consecutive nudges into one undo step
    if (lastNudge && !alignUndo.empty()) {
        for (auto& l : ls) l->Offset = l->Offset + d;
        hlPrim = nullptr;
        invalidate();
    } else {
        shiftLayers(ls, d);
    }
    lastNudge = true;
    if (!ls.empty()) {
        Pt o = ls[0]->Offset;
        setStatus("Offset of " + LayerNames(ls) + ": X " + fmtLen(o.X) + ", Y " + fmtLen(o.Y));
    }
}

void App::showAlignInfo(const Pt* last) {
    infoTitle = "Align layers";
    infoMode = "align";
    infoTop = 0;
    std::vector<InfoLine> lines;
    auto add = [&](const std::string& k, const std::string& v) { lines.push_back({k, v}); };
    lines.push_back({"Layers being moved", "", true});
    for (auto& l : alignMove) add(l->L->Name, "offset " + fmtXY(l->Offset));
    lines.push_back({"Steps", "", true});
    std::string s1 = "1.", s2 = "2.";
    if (alignStage == 0) s1 = "\xE2\x86\x92 1.";
    else s2 = "\xE2\x86\x92 2.";
    if (alignDrillMove) {
        lines.push_back({"Moving drill (red)", alignDrillMove->L->Name});
        lines.push_back({"Reference drill (blue)", alignDrillRef->L->Name});
        lines.push_back({s1 + " Click a via on the RED drill layer"});
        lines.push_back({s2 + " Click the SAME via on the BLUE drill layer"});
        lines.push_back({"Other layers are hidden until you finish (Esc cancels)."});
    } else {
        lines.push_back({s1 + " Click a pad on a layer being moved"});
        lines.push_back({s2 + " Click the matching pad on a reference layer"});
    }
    if (alignStage == 1) add("Picked point", fmtXY(alignFrom));
    if (last) {
        lines.push_back({"Last move", "", true});
        add("\xCE\x94X", fmtLen(last->X));
        add("\xCE\x94Y", fmtLen(last->Y));
        add("Distance", fmtLen(last->Len()));
    }
    lines.push_back({"Tips", "", true});
    lines.push_back({"Ctrl/Shift+click rows to choose the layers to move."});
    lines.push_back({"Snaps to object centres. Ctrl = corners, Shift = free."});
    lines.push_back({"Ctrl+Shift+arrows nudge by one screen pixel."});
    lines.push_back({"Ctrl+Z undoes; Layers \xE2\x80\xBA Reset Offset clears."});
    info = lines;
    invalidate();
}

// ---- info panel ----

void App::refreshInfo() {
    if (infoMode == "measure") showMeasureInfo();
    else if (infoMode == "prim") {
        if (hasSelected) showPrimInfo();
    } else if (infoMode == "apertures") {
        if (LayerP l = activeLayer()) showApertures(l);
    } else if (infoMode == "help") showHelp();
    else if (infoMode == "align") showAlignInfo(nullptr);
    else if (infoMode == "diff") showDiffInfo();
    else if (infoMode == "settings") showSettings();
    else if (infoMode == "layermap") showLayerMap();
    else showInfoDefault();
    invalidate();
}

void App::showInfoDefault() {
    if (LayerP l = activeLayer()) {
        showLayerInfo(l);
        return;
    }
    infoTitle.clear();
    infoMode.clear();
    info = {
        {"Open Gerber (RS-274X / X2) and Excellon drill files"},
        {"with File \xE2\x80\xBA Open, or drag files, a folder or a .zip"},
        {"onto the window."},
        {""},
        {"Press F1 for mouse and keyboard shortcuts."},
    };
}

void App::showMeasureInfo() {
    Pt d = measB - measA;
    double ang = std::atan2(d.Y, d.X) * 180 / gerber::kPi;
    infoTitle = "Measurement";
    infoMode = "measure";
    infoTop = 0;
    info = {
        {"Distance", fmtLen(d.Len())},
        {"\xCE\x94X", fmtLen(std::fabs(d.X))},
        {"\xCE\x94Y", fmtLen(std::fabs(d.Y))},
        {"Angle", su::Format("%.2f\xC2\xB0", ang)},
        {"Start", fmtXY(measA)},
        {"End", fmtXY(measB)},
    };
    if (units == "inch") info.push_back({"Distance", su::Format("%.2f mil", d.Len() / 0.0254)});
    else info.push_back({"Distance", su::Format("%.5f in", d.Len() / 25.4)});
    if (measuring) {
        info.push_back({""});
        info.push_back({"Click to set the end point."});
    }
}

static std::string typeLong(const Layer& l) {
    std::string t = gerber::LayerTypeShort(l.Class.Type);
    if (t.empty()) t = "Unknown";
    if (l.Class.Type == gerber::LayerType::Inner && l.Class.Inner > 0) t += su::Format(" (L%d)", l.Class.Inner);
    if (l.L->IsDrill) t = "Excellon drill";
    else t += "  \xC2\xB7  Gerber";
    return t;
}

void App::showLayerInfo(const LayerP& l) {
    const gerber::Layer& g = *l->L;
    infoTitle = g.Name;
    infoMode = "layer";
    infoTop = 0;
    std::vector<InfoLine> lines;
    auto add = [&](const std::string& k, const std::string& v) { lines.push_back({k, v}); };
    add("Type", typeLong(*l));
    add("File", l->Path);
    if (l->Offset != Pt()) add("Offset (aligned)", fmtXY(l->Offset));
    add("Units in file", g.Units);
    add("Format", g.Format);
    if (g.IsDrill) add("Format source", g.DrillFmtSource);
    if (!g.Generator.empty()) add("Generator", g.Generator);
    if (!g.FileFunction.empty()) add("File function", g.FileFunction);
    if (!g.Box.IsEmpty()) {
        add("Size", fmtLen(g.Box.W()) + " \xC3\x97 " + fmtLen(g.Box.H()));
        add("Lower left", fmtXY({g.Box.MinX, g.Box.MinY}));
        add("Upper right", fmtXY({g.Box.MaxX, g.Box.MaxY}));
    }
    auto cnt = g.Counts();
    lines.push_back({"Objects", "", true});
    if (g.IsDrill) {
        add("Holes", std::to_string(cnt[Kind::Drill]));
        add("Slots / routes", std::to_string(cnt[Kind::Slot]));
        add("Tools", std::to_string(g.Tools.size()));
    } else {
        add("Flashes (pads)", std::to_string(cnt[Kind::Flash]));
        add("Tracks / arcs", std::to_string(cnt[Kind::Track]));
        add("Regions", std::to_string(cnt[Kind::Region]));
        add("Apertures", std::to_string(g.Apertures.size()));
        int clear = 0;
        for (auto& p : g.Prims)
            if (!p.Dark) clear++;
        if (clear > 0) add("Clear-polarity objects", std::to_string(clear));
        if (g.Negative) add("Image polarity", "Negative");
    }
    if (!g.Warnings.empty()) {
        lines.push_back({su::Format("Warnings (%d)", (int)g.Warnings.size()), "", true});
        for (auto& w : g.Warnings) lines.push_back({w, "", false, true});
    }
    lines.push_back({""});
    lines.push_back({"Press A for the aperture / tool list."});
    info = lines;
    invalidate();
}

void App::showApertures(const LayerP& l) {
    const gerber::Layer& g = *l->L;
    infoTitle = g.Name;
    infoMode = "apertures";
    infoTop = 0;
    std::vector<InfoLine> lines;
    if (g.IsDrill) {
        lines.push_back({"Tool \xC3\x97 hits       Diameter", "", true});
        for (auto& t : g.ToolList()) {
            std::string v = fmtSize(t->Dia);
            if (!t->Plated.empty()) v += "  " + t->Plated;
            std::string k = su::Format("T%d  \xC3\x97%d", t->T, t->Hits);
            if (t->Slots > 0) k += su::Format(" +%d slot", t->Slots);
            lines.push_back({k, v});
        }
    } else {
        lines.push_back({"D-code \xC3\x97 uses     Aperture", "", true});
        for (auto& ap : g.ApertureList()) {
            std::string v = convDesc(ap->Desc);
            if (!ap->Func.empty()) v += "  " + ap->Func;
            lines.push_back({su::Format("D%d  \xC3\x97%d", ap->D, ap->Uses), v});
        }
    }
    info = lines;
    invalidate();
}

// Converts the mm numbers in an aperture description to the current units.
std::string App::convDesc(const std::string& d) const {
    if (units != "inch") return d + " mm";
    // split on ' ', 'x', ',' and the UTF-8 'Ø'
    std::string s = su::ReplaceAll(d, "\xC3\x98", " ");
    auto fields = su::FieldsFunc(s, [](char r) { return r == ' ' || r == 'x' || r == ','; });
    std::string out = d;
    for (auto& f : fields) {
        char* end = nullptr;
        double v = std::strtod(f.c_str(), &end);
        if (end != f.c_str() && su::ContainsChar(f, '.')) {
            size_t k = out.find(f);
            if (k != std::string::npos) out.replace(k, f.size(), su::Format("%.2f", v / 0.0254));
        }
    }
    return out + " mil";
}

void App::showPrimInfo() {
    if (!hasSelected) return;
    const gerber::Prim& p = *selected.prim;
    const gerber::Layer& g = *selected.data;
    infoTitle = g.Name;
    infoMode = "prim";
    infoTop = 0;
    std::vector<InfoLine> lines;
    auto add = [&](const std::string& k, const std::string& v) { lines.push_back({k, v}); };
    lines.push_back({gerber::KindName(p.kind), "", true});
    if (hits.size() > 1) add("Overlapping", su::Format("%d of %d (click again to cycle)", hitIdx + 1, (int)hits.size()));
    add("Layer", g.Name);
    if (selected.layer->Offset != Pt()) {
        add("Layer offset", fmtXY(selected.layer->Offset));
        add("", "(positions below are file coordinates)");
    }
    if (!p.Dark) add("Polarity", "Clear (erases)");
    if (g.IsDrill) {
        auto it = g.Tools.find(p.D);
        if (it != g.Tools.end()) {
            add("Tool", su::Format("T%d", it->second->T));
            add("Diameter", fmtSize(it->second->Dia));
            if (!it->second->Plated.empty()) add("Plating", it->second->Plated);
        }
    } else if (p.D > 0) {
        auto it = g.Apertures.find(p.D);
        if (it != g.Apertures.end()) {
            add("Aperture", su::Format("D%d", p.D));
            add("Shape", convDesc(it->second->Desc));
            if (!it->second->Func.empty()) add("Function", it->second->Func);
        }
    }
    switch (p.shape->Type()) {
        case ShapeType::Stroke: {
            auto& s = static_cast<const gerber::Stroke&>(*p.shape);
            if (p.kind == Kind::Flash) {
                add("Centre", fmtXY(p.Off));
                break;
            }
            add("Width", fmtSize(s.W));
            segInfo(lines, s.Segs, p.Off);
            break;
        }
        case ShapeType::Sweep: segInfo(lines, static_cast<const gerber::Sweep&>(*p.shape).Segs, p.Off); break;
        case ShapeType::Polygon: {
            auto& s = static_cast<const gerber::Polygon&>(*p.shape);
            if (p.kind == Kind::Region) {
                add("Vertices", std::to_string(s.Pts.size()));
                add("Area", fmtArea(s.Area()));
            } else {
                add("Centre", fmtXY(p.Off));
            }
            break;
        }
        case ShapeType::Circle: {
            auto& s = static_cast<const gerber::Circle&>(*p.shape);
            add("Centre", fmtXY(s.C + p.Off));
            if (p.kind == Kind::Flash && p.D > 0) add("Diameter", fmtSize(2 * s.R));
            break;
        }
        default: add("Centre", fmtXY(p.Off));
    }
    const BBox& b = p.Box;
    add("Bounding box", fmtLen(b.W()) + " \xC3\x97 " + fmtLen(b.H()));
    if (p.Attr) {
        const gerber::ObjAttr& at = *p.Attr;
        lines.push_back({"X2 attributes", "", true});
        if (!at.Net.empty()) add("Net", at.Net);
        if (!at.Comp.empty()) add("Component", at.Comp);
        if (!at.Pin.empty()) add("Pin", at.PinName.empty() ? at.Pin : at.Pin + " (" + at.PinName + ")");
        for (auto& kv : at.Other) add(kv.first, kv.second);  // std::map: sorted keys
    }
    info = lines;
}

void App::segInfo(std::vector<InfoLine>& lines, const std::vector<gerber::Seg>& segs, Pt off) {
    auto add = [&](const std::string& k, const std::string& v) { lines.push_back({k, v}); };
    double total = 0;
    for (auto& s : segs) total += s.Length();
    if (segs.size() == 1) {
        const gerber::Seg& s = segs[0];
        add("Start", fmtXY(s.P0 + off));
        add("End", fmtXY(s.P1 + off));
        if (s.Arc) {
            add("Arc centre", fmtXY(s.C + off));
            add("Radius", fmtLen(s.R));
            add("Sweep", su::Format("%.2f\xC2\xB0", s.Sweep * 180 / gerber::kPi));
        }
        add("Length", fmtLen(total));
        return;
    }
    add("Segments", std::to_string(segs.size()));
    add("Start", fmtXY(segs.front().P0 + off));
    add("End", fmtXY(segs.back().P1 + off));
    add("Total length", fmtLen(total));
}

std::string App::fmtArea(double mm2) const {
    if (units == "inch") return su::Format("%.5f in\xC2\xB2", mm2 / 645.16);
    return su::Format("%.4f mm\xC2\xB2", mm2);
}

}  // namespace app
