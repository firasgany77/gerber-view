// Toolbar, layer list, info panel and status bar.
#include <algorithm>
#include <cmath>

#include "../util/strutil.h"
#include "app.h"

namespace app {

std::vector<App::TbButton> App::toolbarButtons() const {
    std::string unitLbl = units == "inch" ? "inch" : "mm";
    auto btn = [](const char* l, int cmd, const char* tip, std::function<bool(const App&)> on = nullptr) {
        TbButton b;
        b.label = l;
        b.cmd = cmd;
        b.tip = tip;
        b.on = std::move(on);
        return b;
    };
    TbButton sep;
    sep.sep = true;
    return {
        btn("Open", cmdOpen, "Open Gerber / drill files or a .zip (Ctrl+O)"),
        btn("Folder", cmdOpenFolder, "Open every Gerber / drill file in a folder (Ctrl+Shift+O)"),
        btn("Reload", cmdReload, "Reload all files from disk (F5)"),
        sep,
        btn("Fit", cmdFit, "Zoom to fit all visible layers (F / Home)"),
        btn("Zoom +", cmdZoomIn, "Zoom in (+ or mouse wheel)"),
        btn("Zoom \xE2\x88\x92", cmdZoomOut, "Zoom out (- or mouse wheel)"),
        sep,
        btn("Pan", cmdToolPan, "Pan tool: drag to move the view (P). Middle/right drag pans in any tool.",
            [](const App& a) { return a.tool == Tool::Pan; }),
        btn("Zoom box", cmdToolZoom, "Zoom box: drag a rectangle to zoom into (Z)",
            [](const App& a) { return a.tool == Tool::Zoom; }),
        btn("Measure", cmdToolMeasure,
            "Measure: click two points; snaps to pad centres and track ends (M). Hold Shift to disable snapping.",
            [](const App& a) { return a.tool == Tool::Measure; }),
        btn("Query", cmdToolQuery, "Query: click an object to see its aperture, size, position and net (Q)",
            [](const App& a) { return a.tool == Tool::Query; }),
        btn("Diff", cmdDiff,
            "Diff: pair the layers of two designs (red 100 % / yellow 40 %), then drag a window to export one image "
            "per pair (D)",
            [](const App& a) { return a.tool == Tool::Diff; }),
        btn("Align", cmdToolAlign,
            "Align layers: click a pad on the selected layer(s), then the matching pad on a reference layer (L). "
            "Ctrl+Z undoes.",
            [](const App& a) { return a.tool == Tool::Align; }),
        sep,
        btn("Bottom", cmdMirror, "View from the bottom side (mirror X) (B)", [](const App& a) { return a.mirror; }),
        btn("Rotate", cmdRotate, "Rotate the view 90\xC2\xB0 (R)"),
        btn("Outline", cmdOutline, "Draw objects as outlines instead of filled (O)",
            [](const App& a) { return a.outline; }),
        btn("Transparent", cmdTransparent, "Make all layers semi-transparent (T)",
            [](const App& a) { return a.transparent; }),
        sep,
        btn(unitLbl.c_str(), cmdUnits, "Toggle units between millimetres and inches (U)"),
    };
}

std::vector<Rect> App::toolbarLayout() {
    auto btns = toolbarButtons();
    std::vector<Rect> rects(btns.size());
    int x = px(6), h = toolbarH(), pad = px(10);
    for (size_t i = 0; i < btns.size(); i++) {
        if (btns[i].sep) {
            rects[i] = Rect(x, px(8), x + px(9), h - px(8));
            x += px(9);
            continue;
        }
        int w = fonts->UI->Width(btns[i].label) + 2 * pad;
        rects[i] = Rect(x, px(5), x + w, h - px(5));
        x += w + px(3);
    }
    return rects;
}

void App::paintToolbar() {
    Rect tb(0, 0, W, toolbarH());
    FillRect(fb, tb, colToolbar);
    FillRect(fb, Rect(0, tb.Y1 - 1, W, tb.Y1), colBorder);
    auto btns = toolbarButtons();
    auto rects = toolbarLayout();
    Font& f = *fonts->UI;
    for (size_t i = 0; i < btns.size(); i++) {
        Rect r = rects[i];
        if (btns[i].sep) {
            int c = (r.X0 + r.X1) / 2;
            FillRect(fb, Rect(c, r.Y0, c + 1, r.Y1), colBorder);
            continue;
        }
        bool on = btns[i].on && btns[i].on(*this);
        if (on) FillRect(fb, r, colPressed);
        else if (hoverBtn == (int)i) FillRect(fb, r, colHover);
        int ty = r.Y0 + (r.Dy() + f.Ascent - f.Descent) / 2;
        f.Draw(fb, r.X0 + (r.Dx() - f.Width(btns[i].label)) / 2, ty, btns[i].label, colText, r);
    }
}

void App::paintPanel() {
    Rect p = panelRect();
    FillRect(fb, p, colPanel);
    Rect sp = splitterRect();
    FillRect(fb, sp, colToolbar);
    FillRect(fb, Rect(sp.X1 - 1, sp.Y0, sp.X1, sp.Y1), colBorder);

    // layers header
    int nShown = 0;
    for (auto& l : layers)
        if (l->Visible) nShown++;
    paintHeader(Rect(p.X0, p.Y0, p.X1, p.Y0 + headerH()),
                su::Format("LAYERS  %d / %d shown", nShown, (int)layers.size()));

    Rect lr = listRect();
    auto& f = *fonts;
    int rh = rowH();
    if (layers.empty()) f.UI->Draw(fb, lr.X0 + px(10), lr.Y0 + rh / 2 + f.UI->Ascent / 2, "No layers loaded", colDim, lr);
    int vis = visibleRows();
    if (listTop > (int)layers.size() - vis) listTop = std::max(0, (int)layers.size() - vis);
    for (int i = listTop; i < (int)layers.size() && i < listTop + vis + 1; i++) {
        Layer& l = *layers[i];
        Rect r(lr.X0, lr.Y0 + (i - listTop) * rh, lr.X1, lr.Y0 + (i - listTop + 1) * rh);
        Rect clip = r.Intersect(lr);
        if (clip.Empty()) continue;
        if (i == active || l.Sel) {
            FillRect(fb, clip, colActive);
            if (i == active) FillRect(fb, Rect(r.X0, clip.Y0, r.X0 + px(3), clip.Y1), colAccent);
        } else if (rowAt(mx, my) == i && drag == DragKind::None) {
            FillRect(fb, clip, colHover);
        }
        Rect cb, sw;
        rowParts(r, cb, sw);
        // checkbox
        StrokeRect(fb, cb.Intersect(clip), colDim, 1);
        if (l.Visible) {
            FillRect(fb, cb.Inset(px(2)).Intersect(clip), colAccent);
            double x0 = cb.X0, y0 = cb.Y0, s = cb.Dx(), w = 1.6 * scale;
            aaLine(clip, x0 + s * 0.22, y0 + s * 0.52, x0 + s * 0.42, y0 + s * 0.72, w, Rgb(255, 255, 255));
            aaLine(clip, x0 + s * 0.42, y0 + s * 0.72, x0 + s * 0.78, y0 + s * 0.3, w, Rgb(255, 255, 255));
        }
        // colour swatch
        RGBA sc = l.Visible ? l.Color : Mix(l.Color, colPanel, 0.6);
        FillRect(fb, sw.Intersect(clip), sc);
        StrokeRect(fb, sw.Intersect(clip), Rgb(0, 0, 0), 1);
        // name + tag
        std::string tag = gerber::LayerTypeShort(l.Class.Type);
        bool moved = l.Offset != Pt();
        if (moved) tag = "\xE2\x86\x94 " + tag;
        int tagW = tag.empty() ? 0 : f.Small->Width(tag) + px(8);
        int nameX = sw.X1 + px(8);
        int nameW = r.X1 - nameX - tagW - px(4);
        RGBA tc = l.Visible ? colText : colDim;
        std::string name = f.UI->ElideMiddle(l.L->Name, nameW);
        int by = r.Y0 + (rh + f.UI->Ascent - f.UI->Descent) / 2;
        f.UI->Draw(fb, nameX, by, name, tc, clip);
        if (!l.L->Warnings.empty())  // small warning dot
            aaDisc(clip, nameX + f.UI->Width(name) + px(6), r.Y0 + rh / 2, 2.5 * scale, colWarn);
        if (!tag.empty()) f.Small->Draw(fb, r.X1 - tagW, by, tag, moved ? Rgb(0, 200, 255) : colDim, clip);
    }
    // drop indicator while dragging a layer
    if (drag == DragKind::Layer) {
        int y = lr.Y0 + (dropIdx - listTop) * rh;
        FillRect(fb, Rect(lr.X0, y - 1, lr.X1, y + 1), colAccent);
    }
    if ((int)layers.size() > vis) paintScrollbar(lr, listTop, vis, (int)layers.size());

    // info
    Rect ih = infoHeaderRect();
    paintHeader(ih, infoTitle.empty() ? "INFO" : "INFO  \xC2\xB7  " + infoTitle);
    Rect ir = infoRect();
    int lh = f.UI->Height + px(3);
    int nVis = std::max(1, (ir.Dy() - px(8)) / lh);
    if (infoTop > (int)info.size() - nVis) infoTop = std::max(0, (int)info.size() - nVis);
    int y = ir.Y0 + px(6) + f.UI->Ascent;
    int kx = ir.X0 + px(10);
    int vx = ir.X0 + px(10) + (ir.Dx() - px(20)) * 36 / 100;
    for (int i = infoTop; i < (int)info.size(); i++) {
        if (y - f.UI->Ascent > ir.Y1) break;
        const InfoLine& ln = info[i];
        if (ln.Head) {
            y += px(3);
            f.Bold->Draw(fb, kx, y, f.Bold->Elide(ln.K, ir.X1 - kx - px(8)), colAccent, ir);
        } else if (ln.Warn) {
            f.UI->Draw(fb, kx, y, f.UI->Elide(ln.K, ir.X1 - kx - px(8)), colWarn, ir);
        } else if (ln.V.empty()) {
            f.UI->Draw(fb, kx, y, f.UI->Elide(ln.K, ir.X1 - kx - px(8)), colText, ir);
        } else {
            f.UI->Draw(fb, kx, y, f.UI->Elide(ln.K, vx - kx - px(6)), colDim, ir);
            f.UI->Draw(fb, vx, y, f.UI->Elide(ln.V, ir.X1 - vx - px(8)), colText, ir);
        }
        y += lh;
    }
    if ((int)info.size() > nVis) paintScrollbar(ir, infoTop, nVis, (int)info.size());
}

void App::paintHeader(Rect r, const std::string& s) {
    FillRect(fb, r, colToolbar);
    FillRect(fb, Rect(r.X0, r.Y1 - 1, r.X1, r.Y1), colBorder);
    FillRect(fb, Rect(r.X0, r.Y0, r.X1, r.Y0 + 1), colBorder);
    Font& f = *fonts->Small;
    f.Draw(fb, r.X0 + px(10), r.Y0 + (r.Dy() + f.Ascent - f.Descent) / 2, f.Elide(s, r.Dx() - px(16)), colDim, r);
}

void App::paintScrollbar(Rect r, int top, int vis, int total) {
    int w = px(4);
    Rect track(r.X1 - w - px(2), r.Y0 + px(2), r.X1 - px(2), r.Y1 - px(2));
    int h = std::max(track.Dy() * vis / total, px(16));
    int y = track.Y0 + (track.Dy() - h) * top / std::max(1, total - vis);
    FillRect(fb, Rect(track.X0, y, track.X1, y + h), Rgb(90, 93, 100));
}

// Checkbox and swatch rectangles of a layer row.
void App::rowParts(Rect r, Rect& cb, Rect& sw) {
    int s = px(14);
    int cy0 = r.Y0 + (r.Dy() - s) / 2;
    cb = Rect(r.X0 + px(10), cy0, r.X0 + px(10) + s, cy0 + s);
    sw = Rect(cb.X1 + px(8), cy0, cb.X1 + px(8) + px(22), cy0 + s);
}

// Layer index under a window point, or -1.
int App::rowAt(int x, int y) {
    Rect lr = listRect();
    if (!lr.Contains(x, y)) return -1;
    int i = listTop + (y - lr.Y0) / rowH();
    if (i < 0 || i >= (int)layers.size()) return -1;
    return i;
}

void App::paintStatus() {
    Rect r(0, H - statusH(), W, H);
    FillRect(fb, r, colToolbar);
    FillRect(fb, Rect(0, r.Y0, W, r.Y0 + 1), colBorder);
    auto& f = *fonts;
    int by = r.Y0 + (r.Dy() + f.UI->Ascent - f.UI->Descent) / 2;
    int x = px(10);
    Rect c = canvasRect();
    if (mouseIn && c.Contains(mx, my) && !layers.empty()) {
        Pt p = toWorld(mx, my);
        std::string s = units == "inch" ? su::Format("X %10.5f  Y %10.5f in", p.X / 25.4, p.Y / 25.4)
                                        : su::Format("X %10.4f  Y %10.4f mm", p.X, p.Y);
        x = f.Mono->Draw(fb, x, by, s, colText, r);
    } else {
        x = f.Mono->Draw(fb, x, by, "X          \xE2\x80\x93  Y          \xE2\x80\x93   ", colDim, r);
    }
    x += px(16);
    std::string zs = units == "inch" ? su::Format("%.4g px/mil", ppm * 0.0254) : su::Format("%.4g px/mm", ppm);
    x = f.UI->Draw(fb, x, by, zs, colDim, r);
    x += px(16);
    FillRect(fb, Rect(x - px(8), r.Y0 + px(5), x - px(8) + 1, r.Y1 - px(5)), colBorder);

    std::string msg;
    RGBA col = colText;
    double since = std::chrono::duration<double>(std::chrono::steady_clock::now() - statusAt).count();
    if (hoverBtn >= 0) {
        auto btns = toolbarButtons();
        if (hoverBtn < (int)btns.size()) msg = btns[hoverBtn].tip;
    } else if (diffBusy.load()) {
        col = colWarn;
        msg = su::Format("Exporting diff images %d / %d \xE2\x80\xA6", diffDone.load(), diffTotal.load());
    } else if (!status.empty() && since < 8) {
        msg = status;
    } else {
        col = colDim;
        switch (tool) {
            case Tool::Pan: msg = "Pan: drag to move \xC2\xB7 wheel to zoom \xC2\xB7 right-click for menu"; break;
            case Tool::Zoom:
                msg = "Zoom box: drag a rectangle \xC2\xB7 click to zoom in \xC2\xB7 Shift+click to zoom out";
                break;
            case Tool::Measure:
                msg = measuring ? "Measure: click the end point \xC2\xB7 Esc cancels"
                                : "Measure: click the start point (snaps to pads / track ends; Shift = no snap)";
                break;
            case Tool::Query:
                msg = "Query: click an object \xC2\xB7 click again to cycle through overlapping objects";
                break;
            case Tool::Diff:
                msg = "Diff: drag a window to export one red/yellow image per layer pair \xC2\xB7 N = next pair "
                      "\xC2\xB7 right-click a layer to re-pair";
                break;
            case Tool::Align:
                msg = alignStage == 0 ? "Align 1/2: click a pad on the layer(s) to move: " + LayerNames(alignMove)
                                      : "Align 2/2: click the matching pad on a reference layer \xC2\xB7 Esc cancels";
                break;
        }
    }
    std::string right;
    if (mirror) right = "BOTTOM VIEW   ";
    if (rot != 0) right += su::Format("ROT %d\xC2\xB0   ", rot * 90);
    int rw = f.UI->Width(right);
    f.UI->Draw(fb, x, by, f.UI->Elide(msg, W - x - rw - px(16)), col, r);
    if (!right.empty()) f.UI->Draw(fb, W - rw - px(4), by, right, colWarn, r);
}

RGBA Mix(RGBA a, RGBA b, double t) {
    auto l = [t](uint8_t x, uint8_t y) { return uint8_t(x * (1 - t) + y * t); };
    return RGBA(l(a.R, b.R), l(a.G, b.G), l(a.B, b.B), 255);
}

}  // namespace app
