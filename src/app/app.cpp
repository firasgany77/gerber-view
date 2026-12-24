// Layout, view transform and painting of the canvas and its overlays.
#include "app.h"

#include <algorithm>
#include <cmath>
#include <thread>

#include "../util/strutil.h"

namespace app {

const char* const AppName = "GerberView";
const char* const Version = "1.5.0";  // 1.5.0 = C++ port of the Go version 1.4.9

const BgColor bgColors[3] = {{"Black", Rgb(0, 0, 0)}, {"Dark gray", Rgb(32, 34, 38)}, {"White", Rgb(255, 255, 255)}};

const RGBA colPanel = Rgb(30, 31, 34);
const RGBA colToolbar = Rgb(40, 41, 45);
const RGBA colBorder = Rgb(58, 60, 66);
const RGBA colText = Rgb(226, 228, 232);
const RGBA colDim = Rgb(150, 153, 160);
const RGBA colAccent = Rgb(76, 141, 255);
const RGBA colHover = Rgb(52, 54, 60);
const RGBA colActive = Rgb(42, 56, 84);
const RGBA colPressed = Rgb(60, 92, 150);
const RGBA colWarn = Rgb(255, 176, 64);
const RGBA colMeasure = Rgb(255, 230, 0);
const RGBA colSnap = Rgb(0, 255, 160);
const RGBA colHilite = Rgb(255, 255, 255);

static bool viewEq(const render::View& a, const render::View& b) {
    return a.CX == b.CX && a.CY == b.CY && a.PPM == b.PPM && a.Mirror == b.Mirror && a.Rot == b.Rot && a.W == b.W &&
           a.H == b.H;
}

bool CovKey::operator==(const CovKey& o) const { return viewEq(v, o.v) && outline == o.outline && gen == o.gen; }

App::App(Host* h) : host(h) {
    loadSettings();
    fonts = NewFonts(scale);
    if (panelW == 0) panelW = 290;
}

App::~App() { WaitIdle(); }

void App::WaitIdle() {
    if (exportThread.joinable()) exportThread.join();
}

void App::SetScale(double s) {
    s = std::max(0.5, std::min(4.0, s));
    if (std::fabs(s - scale) < 1e-3 && fonts) return;
    panelW = int(panelW * s / scale);
    scale = s;
    fonts = NewFonts(s);
    invalidate();
}

int App::px(double v) const { return (int)std::lround(v * scale); }

void App::Resize(int w, int h) {
    w = std::max(w, 1);
    h = std::max(h, 1);
    if (w == W && h == H) return;
    W = w;
    H = h;
    fb.Resize(w, h);
    invalidate();
}

void App::invalidate() {
    if (host) host->Invalidate();
}

// ---- layout ----

void App::clampPanel() {
    int minW = px(180), maxW = W / 2;
    if (maxW < minW) maxW = minW;
    panelW = std::max(minW, std::min(panelW, maxW));
}

Rect App::panelRect() {
    clampPanel();
    return Rect(0, toolbarH(), panelW, H - statusH());
}

Rect App::splitterRect() {
    Rect p = panelRect();
    return Rect(p.X1, p.Y0, p.X1 + splitW(), p.Y1);
}

Rect App::canvasRect() {
    if (W == 0) return Rect();
    Rect s = splitterRect();
    Rect r(s.X1, toolbarH(), W, H - statusH());
    if (r.Dx() < 1 || r.Dy() < 1) return Rect(s.X1, toolbarH(), s.X1 + 1, toolbarH() + 1);
    return r;
}

// layer list area (below its header)
Rect App::listRect() {
    Rect p = panelRect();
    int top = p.Y0 + headerH();
    int avail = p.Dy() - 2 * headerH();
    int want = (int)layers.size() * rowH() + px(4);
    int minH = 4 * rowH();
    int maxH = avail * 62 / 100;
    int h = want;
    if (h < minH) h = minH;
    if (h > maxH) h = maxH;
    if (h < 0) h = 0;
    return Rect(p.X0, top, p.X1, top + h);
}

Rect App::infoHeaderRect() {
    Rect l = listRect();
    return Rect(l.X0, l.Y1, l.X1, l.Y1 + headerH());
}

Rect App::infoRect() {
    Rect h = infoHeaderRect(), p = panelRect();
    return Rect(p.X0, h.Y1, p.X1, p.Y1);
}

int App::visibleRows() { return std::max(1, listRect().Dy() / rowH()); }

// ---- view ----

render::View App::view() {
    Rect c = canvasRect();
    render::View v;
    v.CX = cx;
    v.CY = cy;
    v.PPM = ppm;
    v.Mirror = mirror;
    v.Rot = rot;
    v.W = c.Dx();
    v.H = c.Dy();
    return v;
}

// Window coordinates -> board millimetres.
Pt App::toWorld(int x, int y) {
    Rect c = canvasRect();
    return view().ToWorld(double(x - c.X0) + 0.5, double(y - c.Y0) + 0.5);
}

void App::toWin(Pt p, double& x, double& y) {
    Rect c = canvasRect();
    Pt q = view().ToScreen(p);
    x = q.X + c.X0;
    y = q.Y + c.Y0;
}

// The view as seen by a layer shifted by its offset.
render::View LayerView(render::View v, const Layer& l) {
    v.CX -= l.Offset.X;
    v.CY -= l.Offset.Y;
    return v;
}

BBox App::contentBox(bool visibleOnly) {
    BBox b;
    for (auto& l : layers) {
        if (visibleOnly && !l->Visible) continue;
        b.AddBox(l->L->Box.Offset(l->Offset));
    }
    if (b.IsEmpty() && visibleOnly) return contentBox(false);
    return b;
}

void App::fitBox(const BBox& b) {
    if (b.IsEmpty()) return;
    Rect c = canvasRect();
    double bw = b.W(), bh = b.H();
    if (rot % 2 != 0) std::swap(bw, bh);
    bw = std::max(bw, 1e-3);
    bh = std::max(bh, 1e-3);
    ppm = 0.92 * std::min(c.Dx() / bw, c.Dy() / bh);
    clampZoom();
    Pt ctr = b.Center();
    cx = ctr.X;
    cy = ctr.Y;
    hasView = true;
    invalidate();
}

void App::clampZoom() { ppm = std::max(0.02, std::min(ppm, 200000.0)); }

void App::zoomAt(int x, int y, double f) {
    Pt before = toWorld(x, y);
    ppm *= f;
    clampZoom();
    Pt after = toWorld(x, y);
    cx += before.X - after.X;
    cy += before.Y - after.Y;
    invalidate();
}

void App::panBy(int dx, int dy) {
    Rect c = canvasRect();
    int ox = c.X0 + c.Dx() / 2, oy = c.Y0 + c.Dy() / 2;
    Pt p0 = toWorld(ox, oy), p1 = toWorld(ox + dx, oy + dy);
    cx -= p1.X - p0.X;
    cy -= p1.Y - p0.Y;
    invalidate();
}

// ---- formatting ----

std::string App::fmtLen(double mm) const {
    if (units == "inch") return su::Format("%.5f in", mm / 25.4);
    return su::Format("%.4f mm", mm);
}

// A size in the current unit plus the other common one.
std::string App::fmtSize(double mm) const {
    if (units == "inch") return su::Format("%.2f mil (%.4f mm)", mm / 0.0254, mm);
    return su::Format("%.4f mm (%.2f mil)", mm, mm / 0.0254);
}

std::string App::fmtXY(Pt p) const {
    if (units == "inch") return su::Format("%.5f, %.5f in", p.X / 25.4, p.Y / 25.4);
    return su::Format("%.4f, %.4f mm", p.X, p.Y);
}

void App::setStatus(const std::string& s) {
    status = s;
    statusAt = std::chrono::steady_clock::now();
    invalidate();
}

// ---- painting ----

Image* App::Paint() {
    if (W == 0) return &fb;
    paintCanvas();
    paintToolbar();
    paintPanel();
    paintStatus();
    return &fb;
}

RGBA App::bg() const { return bgColors[bgIndex % 3].c; }

double App::effOpacity(const Layer& l) const {
    double op = l.Opacity;
    if (transparent && op > 0.6) op = 0.6;
    return op;
}

// Visible layers bottom -> top.
Layers App::drawOrder() {
    Layers out;
    for (int i = (int)layers.size() - 1; i >= 0; i--)
        if (layers[i]->Visible) out.push_back(layers[i]);
    if (mirror) {
        // looking from the bottom: reverse the stack, but keep drill/outline on top
        Layers stack, top;
        for (auto& l : out) {
            if (l->Class.Type == gerber::LayerType::Drill || l->Class.Type == gerber::LayerType::Outline)
                top.push_back(l);
            else
                stack.push_back(l);
        }
        std::reverse(stack.begin(), stack.end());
        out = stack;
        out.insert(out.end(), top.begin(), top.end());
    }
    if (diffMode) {
        // red group underneath, yellow (40 %) on top
        Layers r, y, o;
        for (auto& l : out) {
            if (l->Group == 1) r.push_back(l);
            else if (l->Group == 2) y.push_back(l);
            else o.push_back(l);
        }
        out = o;
        out.insert(out.end(), r.begin(), r.end());
        out.insert(out.end(), y.begin(), y.end());
    }
    return out;
}

std::string App::boardSignature(const render::View& v) {
    std::string s = su::Format("%.17g,%.17g,%.17g,%d,%d,%d,%d|%d|%d|%d", v.CX, v.CY, v.PPM, (int)v.Mirror, v.Rot, v.W, v.H,
                               (int)outline, bgIndex, (int)transparent);
    for (auto& l : drawOrder())
        s += su::Format("|%p:%d:%d,%d,%d,%d:%.3f:%.17g,%.17g", (void*)l.get(), l->gen, l->Color.R, l->Color.G,
                        l->Color.B, l->Color.A, l->Opacity, l->Offset.X, l->Offset.Y);
    return s;
}

void App::renderBoard(const render::View& v) {
    std::string key = boardSignature(v);
    if (hasBoard && board.W == v.W && board.H == v.H && key == boardKey) return;
    auto t0 = std::chrono::steady_clock::now();
    Layers order = drawOrder();
    // (re)build coverage for layers whose key changed, in parallel
    std::vector<std::pair<Layer*, CovKey>> todo;
    for (auto& l : order) {
        CovKey k;
        k.v = LayerView(v, *l);
        k.outline = outline;
        k.gen = l->gen;
        if (l->hasCov && l->covKey == k && l->cov.size() == (size_t)v.W * v.H) continue;
        todo.push_back({l.get(), k});
    }
    if (!todo.empty()) {
        std::atomic<size_t> next{0};
        bool ol = outline;
        auto worker = [&]() {
            for (;;) {
                size_t i = next.fetch_add(1);
                if (i >= todo.size()) return;
                Layer* l = todo[i].first;
                const CovKey& k = todo[i].second;
                try {
                    render::LayerCoverage(*l->L, k.v, ol, l->cov);
                } catch (const std::exception& e) {
                    // never take the whole app down because of one odd file
                    l->cov.assign((size_t)v.W * v.H, 0);
                    l->L->Warnings.push_back(std::string("Render error: ") + e.what());
                }
                l->covKey = k;
                l->hasCov = true;
            }
        };
        int nw = std::max(1, std::min((int)std::thread::hardware_concurrency(), (int)todo.size()));
        std::vector<std::thread> th;
        for (int i = 1; i < nw; i++) th.emplace_back(worker);
        worker();
        for (auto& t : th) t.join();
    }
    if (!hasBoard || board.W != v.W || board.H != v.H) {
        board.Resize(v.W, v.H);
        hasBoard = true;
    }
    std::vector<render::LayerPaint> paints;
    for (auto& l : order) {
        RGBA col = l->Color;
        if (bgIndex == 2 && int(col.R) + int(col.G) + int(col.B) > 3 * 215)
            col = Rgb(70, 70, 76);  // keep white silkscreen / drills visible on a white background
        render::LayerPaint p;
        p.Cov = l->cov.data();
        p.Color = col;
        p.Opacity = effOpacity(*l);
        paints.push_back(p);
    }
    render::Compose(board, Rect(0, 0, v.W, v.H), bg(), paints);
    boardKey = key;
    lastRenderMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    // free coverage of hidden layers to save memory
    for (auto& l : layers) {
        if (!l->Visible && l->hasCov && layers.size() > 8) {
            l->cov.clear();
            l->cov.shrink_to_fit();
            l->hasCov = false;
        }
    }
}

static void blit(Image& dst, int atX, int atY, const Image& src) {
    Rect r = Rect(0, 0, src.W, src.H).Translate(atX, atY).Intersect(Rect(0, 0, dst.W, dst.H));
    for (int y = r.Y0; y < r.Y1; y++) {
        int sy = y - atY, sx = r.X0 - atX;
        std::copy(src.At(sx, sy), src.At(sx, sy) + r.Dx() * 4, dst.At(r.X0, y));
    }
}

void App::paintCanvas() {
    Rect c = canvasRect();
    render::View v = view();
    if (layers.empty()) {
        FillRect(fb, c, bg());
        paintEmptyHint(c);
        return;
    }
    if (drag == DragKind::Pan && (panShiftX != 0 || panShiftY != 0) && hasBoard) {
        // fast pan: shift the last image, render properly when released
        FillRect(fb, c, bg());
        blit(fb, c.X0 + panShiftX, c.Y0 + panShiftY, board);
    } else {
        panShiftX = panShiftY = 0;
        renderBoard(v);
        blit(fb, c.X0, c.Y0, board);
        paintHighlight(c, v);
    }
    paintOverlays(c, v);
}

void App::paintEmptyHint(Rect c) {
    auto& f = *fonts;
    const char* lines[] = {"Drop Gerber / Excellon drill files, a folder or a .zip here",
                           "or use File \xE2\x80\xBA Open (Ctrl+O)"};
    RGBA col = bgIndex == 2 ? Rgb(90, 90, 96) : colDim;
    int y = c.Y0 + c.Dy() / 2 - f.UI->Height;
    for (int i = 0; i < 2; i++) {
        Font& ft = i == 0 ? *f.Bold : *f.UI;
        int w = ft.Width(lines[i]);
        ft.Draw(fb, c.X0 + (c.Dx() - w) / 2, y, lines[i], col, c);
        y += f.UI->Height + px(6);
    }
}

void App::paintHighlight(Rect c, render::View v) {
    if (!hasSelected) return;
    const gerber::Prim* p = selected.prim;
    v = LayerView(v, *selected.layer);
    CovKey k;
    k.v = v;
    k.gen = selected.layer->gen;
    if (hlPrim != p || hlKey != k || hlMask.size() != (size_t)v.W * v.H) {
        render::PrimMask(*p, v, hlMask);
        hlKey = k;
        hlPrim = p;
        hlData = selected.data;
    }
    RGBA col = colHilite, edge = Rgb(0, 210, 255);
    if (bgIndex == 2) {
        col = Rgb(0, 0, 0);
        edge = Rgb(255, 0, 160);
    }
    const auto& m = hlMask;
    int Wd = v.W, Hd = v.H;
    const BBox& b = p->Box;
    // only scan the object's screen bounding box
    Pt s0 = v.ToScreen({b.MinX, b.MinY}), s1 = v.ToScreen({b.MaxX, b.MaxY});
    int bx0 = std::max(0, int(std::min(s0.X, s1.X)) - 3), bx1 = std::min(Wd, int(std::max(s0.X, s1.X)) + 4);
    int by0 = std::max(0, int(std::min(s0.Y, s1.Y)) - 3), by1 = std::min(Hd, int(std::max(s0.Y, s1.Y)) + 4);
    for (int y = by0; y < by1; y++) {
        uint8_t* row = fb.At(c.X0, c.Y0 + y);
        for (int x = bx0; x < bx1; x++) {
            uint32_t mv = m[(size_t)y * Wd + x];
            if (mv == 0) continue;
            RGBA cc = col;
            uint32_t al = mv * 170 / 255;
            // outline: covered pixel next to an uncovered one
            if (mv >= 128 && (x == 0 || x == Wd - 1 || y == 0 || y == Hd - 1 || m[(size_t)y * Wd + x - 1] < 128 ||
                              m[(size_t)y * Wd + x + 1] < 128 || m[(size_t)(y - 1) * Wd + x] < 128 ||
                              m[(size_t)(y + 1) * Wd + x] < 128)) {
                cc = edge;
                al = 255;
            }
            uint8_t* q = row + x * 4;
            q[0] = uint8_t((uint32_t(q[0]) * (255 - al) + uint32_t(cc.R) * al) / 255);
            q[1] = uint8_t((uint32_t(q[1]) * (255 - al) + uint32_t(cc.G) * al) / 255);
            q[2] = uint8_t((uint32_t(q[2]) * (255 - al) + uint32_t(cc.B) * al) / 255);
        }
    }
}

// ---- overlay vector drawing ----

void App::ovDraw(Rect clip, double x0, double y0, double x1, double y1, RGBA col,
                 const std::function<void(render::Raster&)>& fn) {
    if (!(std::isfinite(x0) && std::isfinite(y0) && std::isfinite(x1) && std::isfinite(y1))) return;
    // clamp to sane values before converting to int
    auto ci = [](double v) { return (int)std::max(-1e8, std::min(1e8, v)); };
    Rect r = Rect(ci(std::floor(x0)) - 2, ci(std::floor(y0)) - 2, ci(std::ceil(x1)) + 2, ci(std::ceil(y1)) + 2)
                 .Intersect(clip);
    if (r.Empty()) return;
    size_t n = (size_t)r.Dx() * r.Dy();
    render::Target t;
    t.Buf.swap(ovBuf);
    t.Buf.assign(n, 0);
    t.Stride = r.Dx();
    t.X0 = r.X0;
    t.Y0 = r.Y0;
    t.X1 = r.X1;
    t.Y1 = r.Y1;
    raster.Outline = false;
    raster.Reset(r.X0, r.Y0, r.X1, r.Y1);
    fn(raster);
    raster.Resolve(t, true);
    BlendMask(fb, t.Buf.data(), r.Dx(), r.Dy(), r.X0, r.Y0, col, clip);
    ovBuf.swap(t.Buf);
}

void App::aaLine(Rect clip, double x0, double y0, double x1, double y1, double w, RGBA col) {
    ovDraw(clip, std::min(x0, x1) - w, std::min(y0, y1) - w, std::max(x0, x1) + w, std::max(y0, y1) + w, col,
           [&](render::Raster& r) { r.Line(x0, y0, x1, y1, w); });
}

void App::aaRing(Rect clip, double rcx, double rcy, double rad, double w, RGBA col) {
    ovDraw(clip, rcx - rad - w, rcy - rad - w, rcx + rad + w, rcy + rad + w, col, [&](render::Raster& r) {
        const int n = 48;
        std::vector<double> outer, inner;
        for (int i = 0; i < n; i++) {
            double t = 2 * gerber::kPi * i / n;
            outer.push_back(rcx + (rad + w / 2) * std::cos(t));
            outer.push_back(rcy + (rad + w / 2) * std::sin(t));
            double t2 = -t;
            inner.push_back(rcx + (rad - w / 2) * std::cos(t2));
            inner.push_back(rcy + (rad - w / 2) * std::sin(t2));
        }
        r.ContourRaw(outer);
        r.ContourRaw(inner);
    });
}

void App::aaDisc(Rect clip, double dcx, double dcy, double rad, RGBA col) {
    ovDraw(clip, dcx - rad, dcy - rad, dcx + rad, dcy + rad, col, [&](render::Raster& r) {
        const int n = 32;
        std::vector<double> pts;
        for (int i = 0; i < n; i++) {
            double t = 2 * gerber::kPi * i / n;
            pts.push_back(dcx + rad * std::cos(t));
            pts.push_back(dcy + rad * std::sin(t));
        }
        r.Contour(pts);
    });
}

void App::label(Rect clip, int x, int y, const std::string& s, RGBA fg, RGBA bgc) {
    Font& f = *fonts->UI;
    int pad = px(5);
    int w = f.Width(s) + 2 * pad, h = f.Height + px(4);
    Rect r(x, y, x + w, y + h);
    // keep inside the canvas
    if (r.X1 > clip.X1) r = r.Translate(-(r.X1 - clip.X1), 0);
    if (r.Y1 > clip.Y1) r = r.Translate(0, -(r.Y1 - clip.Y1));
    if (r.X0 < clip.X0) r = r.Translate(clip.X0 - r.X0, 0);
    if (r.Y0 < clip.Y0) r = r.Translate(0, clip.Y0 - r.Y0);
    FillRect(fb, r, bgc);
    f.Draw(fb, r.X0 + pad, r.Y0 + px(2) + f.Ascent, s, fg, clip);
}

void App::paintOverlays(Rect c, const render::View&) {
    RGBA lineCol = bgIndex == 2 ? Rgb(170, 170, 175) : Rgb(90, 90, 96);
    // origin marker
    if (showOrigin) {
        double ox, oy;
        toWin(Pt(), ox, oy);
        double s = px(10);
        aaLine(c, ox - s, oy, ox + s, oy, 1, Rgb(200, 60, 60));
        aaLine(c, ox, oy - s, ox, oy + s, 1, Rgb(200, 60, 60));
    }
    // cursor crosshair for precision tools
    if (mouseIn && (tool == Tool::Measure || tool == Tool::Query || tool == Tool::Align) && c.Contains(mx, my)) {
        FillRect(fb, Rect(c.X0, my, c.X1, my + 1), WithAlpha(lineCol, 160));
        FillRect(fb, Rect(mx, c.Y0, mx + 1, c.Y1), WithAlpha(lineCol, 160));
    }
    // zoom box / diff window
    if (drag == DragKind::ZoomBox || drag == DragKind::DiffBox) {
        Rect r = RectFrom(pressX, pressY, mx, my);
        RGBA col = colAccent;
        if (drag == DragKind::DiffBox && diffPicking) {
            col = Rgb(255, 80, 220);
            label(c, r.X0, r.Y0 - px(26), "overlap check area", Rgb(0, 0, 0), WithAlpha(col, 230));
        } else if (drag == DragKind::DiffBox) {
            col = Rgb(0, 220, 255);
            Pt d = toWorld(r.X1, r.Y1) - toWorld(r.X0, r.Y0);
            label(c, r.X1 + px(6), r.Y1 + px(4),
                  fmtLen(std::fabs(d.X)) + " \xC3\x97 " + fmtLen(std::fabs(d.Y)), Rgb(0, 0, 0), WithAlpha(col, 230));
        }
        FillRect(fb, r.Intersect(c), WithAlpha(col, 40));
        StrokeRect(fb, r.Intersect(c), col, std::max(1, px(1.5)));
    } else if (tool == Tool::Diff && !pairRegion.IsEmpty() && pairRegion.W() > 0 && diffCur < 0) {
        // show where the pairing was checked
        double x0, y0, x1, y1;
        toWin({pairRegion.MinX, pairRegion.MinY}, x0, y0);
        toWin({pairRegion.MaxX, pairRegion.MaxY}, x1, y1);
        Rect r(int(std::min(x0, x1)), int(std::min(y0, y1)), int(std::max(x0, x1)), int(std::max(y0, y1)));
        StrokeRect(fb, r.Intersect(c), Rgb(255, 80, 220), 1);
    }
    if (drag != DragKind::DiffBox && hasDiffWin && tool == Tool::Diff) {
        double x0, y0, x1, y1;
        toWin(diffWin[0], x0, y0);
        toWin(diffWin[1], x1, y1);
        Rect r(int(std::min(x0, x1)), int(std::min(y0, y1)), int(std::max(x0, x1)), int(std::max(y0, y1)));
        StrokeRect(fb, r.Intersect(c), Rgb(0, 220, 255), std::max(1, px(1.5)));
    }
    // measurement
    if (measuring || hasMeasure) {
        double ax, ay, bx, by;
        toWin(measA, ax, ay);
        toWin(measB, bx, by);
        double w = std::max(1.5, 1.5 * scale);
        aaLine(c, ax, ay, bx, by, w, colMeasure);
        aaRing(c, ax, ay, px(4), 1.5, colMeasure);
        aaRing(c, bx, by, px(4), 1.5, colMeasure);
        Pt d = measB - measA;
        int lx = int((ax + bx) / 2) + px(8), ly = int((ay + by) / 2) + px(6);
        label(c, lx, ly, fmtLen(d.Len()), Rgb(0, 0, 0), WithAlpha(colMeasure, 230));
    }
    // alignment rubber band
    if (tool == Tool::Align && alignStage == 1) {
        double ax, ay, bx = mx, by = my;
        toWin(alignFrom, ax, ay);
        if (hasSnap) toWin(snapPt, bx, by);
        RGBA alc = Rgb(0, 200, 255);
        aaLine(c, ax, ay, bx, by, std::max(1.5, 1.5 * scale), alc);
        aaRing(c, ax, ay, px(6), 2, alc);
        std::string lbl = alignDrillRef ? "\xE2\x86\x92 same via on the blue drill" : "\xE2\x86\x92 reference pad";
        label(c, int(bx) + px(10), int(by) + px(10), lbl, Rgb(0, 0, 0), WithAlpha(alc, 230));
    }
    // snap indicator
    if (hasSnap && (tool == Tool::Measure || tool == Tool::Align) && mouseIn) {
        double sx, sy;
        toWin(snapPt, sx, sy);
        double s = px(6);
        ovDraw(c, sx - s - 2, sy - s - 2, sx + s + 2, sy + s + 2, colSnap, [&](render::Raster& r) {
            r.Line(sx - s, sy, sx, sy - s, 1.5);
            r.Line(sx, sy - s, sx + s, sy, 1.5);
            r.Line(sx + s, sy, sx, sy + s, 1.5);
            r.Line(sx, sy + s, sx - s, sy, 1.5);
        });
    }
    paintScaleBar(c);
}

void App::paintScaleBar(Rect c) {
    double target = px(110) / ppm;  // mm for ~110 px
    double unit = 1.0;
    std::string name = "mm";
    if (units == "inch") {
        unit = 0.0254;  // mil
        name = "mil";
    }
    double val = target / unit;
    // nice number 1/2/5 x 10^n
    double e = std::pow(10, std::floor(std::log10(val)));
    double nice = e;
    for (double m : {1.0, 2.0, 5.0, 10.0})
        if (m * e <= val) nice = m * e;
    double lenPx = nice * unit * ppm;
    if (lenPx < 4 || std::isnan(lenPx) || std::isinf(lenPx)) return;
    std::string txt = su::FmtG(nice) + " " + name;
    if (name == "mil" && nice >= 1000) txt = su::FmtG(nice / 1000) + " in";
    else if (name == "mm" && nice < 0.1) txt = su::FmtG(nice * 1000) + " \xC2\xB5m";
    RGBA col = bgIndex == 2 ? Rgb(40, 40, 45) : Rgb(200, 200, 205);
    int x0 = c.X0 + px(14), y0 = c.Y1 - px(14);
    FillRect(fb, Rect(x0, y0, x0 + int(lenPx), y0 + px(2)), col);
    FillRect(fb, Rect(x0, y0 - px(5), x0 + px(1) + 1, y0 + px(2)), col);
    FillRect(fb, Rect(x0 + int(lenPx) - px(1) - 1, y0 - px(5), x0 + int(lenPx), y0 + px(2)), col);
    fonts->Small->Draw(fb, x0, y0 - px(7), txt, col, c);
}

}  // namespace app
