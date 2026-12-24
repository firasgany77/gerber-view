#include "render.h"

#include <algorithm>
#include <cmath>
#include <thread>

namespace render {

using gerber::Affine;
using gerber::BBox;
using gerber::kPi;
using gerber::Pt;
using gerber::ShapeType;

Affine View::Matrix() const {
    Affine m = gerber::TranslateAffine(-CX, -CY);
    if (Mirror) m = gerber::ScaleAffine(-1, 1).Mul(m);
    Affine q;
    switch (((Rot % 4) + 4) % 4) {
        case 1: q.A = 0; q.B = 1; q.C = -1; q.D = 0; m = q.Mul(m); break;
        case 2: q.A = -1; q.B = 0; q.C = 0; q.D = -1; m = q.Mul(m); break;
        case 3: q.A = 0; q.B = -1; q.C = 1; q.D = 0; m = q.Mul(m); break;
    }
    m = gerber::ScaleAffine(PPM, -PPM).Mul(m);
    m = gerber::TranslateAffine(double(W) / 2, double(H) / 2).Mul(m);
    return m;
}

Pt View::ToWorld(double x, double y) const {
    Affine m = Matrix();
    double det = m.Det();
    x -= m.E;
    y -= m.F;
    return {(m.D * x - m.C * y) / det, (-m.B * x + m.A * y) / det};
}

Renderer::Renderer(const View& v, bool outline) : M(v.Matrix()), PPM(v.PPM) {
    sgn = M.Det() < 0 ? -1 : 1;
    R.Outline = outline;
}

bool Renderer::screenBox(const BBox& b, int& ox0, int& oy0, int& ox1, int& oy1) const {
    if (b.IsEmpty()) return false;
    Pt cs[4] = {{b.MinX, b.MinY}, {b.MaxX, b.MinY}, {b.MaxX, b.MaxY}, {b.MinX, b.MaxY}};
    double xs[4], ys[4];
    for (int i = 0; i < 4; i++) {
        Pt q = M.Apply(cs[i]);
        xs[i] = q.X;
        ys[i] = q.Y;
    }
    double x0 = std::min(std::min(xs[0], xs[1]), std::min(xs[2], xs[3]));
    double x1 = std::max(std::max(xs[0], xs[1]), std::max(xs[2], xs[3]));
    double y0 = std::min(std::min(ys[0], ys[1]), std::min(ys[2], ys[3]));
    double y1 = std::max(std::max(ys[0], ys[1]), std::max(ys[2], ys[3]));
    // 1.5 px margin for anti-aliasing / minimum hairline widths
    x0 -= 1.5; y0 -= 1.5; x1 += 1.5; y1 += 1.5;
    if (x1 < -1e9 || y1 < -1e9 || x0 > 1e9 || y0 > 1e9) return false;
    if (std::isnan(x0) || std::isnan(y0) || std::isnan(x1) || std::isnan(y1)) return false;
    ox0 = (int)std::floor(std::max(x0, -1e9));
    oy0 = (int)std::floor(std::max(y0, -1e9));
    ox1 = (int)std::ceil(std::min(x1, 1e9));
    oy1 = (int)std::ceil(std::min(y1, 1e9));
    return true;
}

void Renderer::DrawPrim(Target& t, const gerber::Prim& p, bool invert) {
    DrawShape(t, *p.shape, p.Off, p.Dark != invert, p.Box);
}

void Renderer::DrawShape(Target& t, const gerber::Shape& s, Pt off, bool dark, BBox worldBox) {
    if (worldBox.IsEmpty()) worldBox = s.Bounds().Offset(off);
    int x0, y0, x1, y1;
    if (!screenBox(worldBox, x0, y0, x1, y1)) return;
    x0 = std::max(x0, t.X0);
    y0 = std::max(y0, t.Y0);
    x1 = std::min(x1, t.X1);
    y1 = std::min(y1, t.Y1);
    if (x0 >= x1 || y0 >= y1) return;
    if (s.Type() == ShapeType::Composite) {
        auto& c = static_cast<const gerber::Composite&>(s);
        if (!c.HasClear() || R.Outline) {
            for (auto& it : c.Items)
                if (R.Outline || it.Dark) DrawShape(t, *it.shape, off + it.Off, dark, BBox());
            return;
        }
        Target m;
        m.Buf.assign((size_t)(x1 - x0) * (y1 - y0), 0);
        m.Stride = x1 - x0;
        m.X0 = x0; m.Y0 = y0; m.X1 = x1; m.Y1 = y1;
        for (auto& it : c.Items) DrawShape(m, *it.shape, off + it.Off, it.Dark, BBox());
        t.Apply(m, dark);
        return;
    }
    R.Reset(x0, y0, x1, y1);
    emit(s, off);
    R.Resolve(t, dark);
}

int SegCount(double rpx, double sweep) {
    double n;
    if (rpx > 0.5) {
        double step = 2 * std::acos(1 - 0.2 / rpx);
        n = std::fabs(sweep) / step;
    } else {
        n = 6 * std::fabs(sweep) / (2 * kPi);
    }
    n = std::ceil(n);
    if (!(n >= 3)) n = 3;
    if (n > 2048) n = 2048;
    return (int)n;
}

void Renderer::circle(double cx, double cy, double r) {
    int n = std::max(SegCount(r, 2 * kPi), 8);
    pts.clear();
    for (int i = 0; i < n; i++) {
        double a = 2 * kPi * i / n;
        pts.push_back(cx + r * std::cos(a));
        pts.push_back(cy + r * std::sin(a));
    }
    R.Contour(pts);
}

void Renderer::emit(const gerber::Shape& s, Pt off) {
    switch (s.Type()) {
        case ShapeType::Circle: {
            auto& v = static_cast<const gerber::Circle&>(s);
            Pt c = M.Apply(v.C + off);
            circle(c.X, c.Y, v.R * PPM);
            break;
        }
        case ShapeType::Polygon: {
            auto& v = static_cast<const gerber::Polygon&>(s);
            pts.clear();
            for (auto& p : v.Pts) {
                Pt q = M.Apply(p + off);
                pts.push_back(q.X);
                pts.push_back(q.Y);
            }
            R.Contour(pts);
            break;
        }
        case ShapeType::Stroke: {
            auto& v = static_cast<const gerber::Stroke&>(s);
            double hw = v.W / 2 * PPM;
            if (hw < 0.5) hw = 0.5;  // keep zero-width / hairline strokes visible
            if (R.Outline) {
                outlineStroke(v, off, hw);
                return;
            }
            for (auto& sg : v.Segs) {
                if (sg.Arc) {
                    arcStroke(sg, off, hw);
                } else {
                    Pt a = M.Apply(sg.P0 + off), b = M.Apply(sg.P1 + off);
                    capsule(a.X, a.Y, b.X, b.Y, hw);
                }
            }
            break;
        }
        case ShapeType::Sweep: {
            auto& v = static_cast<const gerber::Sweep&>(s);
            for (auto& sg : v.Segs) {
                if (!sg.Arc) {
                    sweepLine(sg.P0 + off, sg.P1 + off, v.Ap);
                    continue;
                }
                int n = SegCount(sg.R * PPM, sg.Sweep);
                Pt prev = sg.P0 + off;
                for (int k = 1; k <= n; k++) {
                    Pt p = sg.PointAt(double(k) / n) + off;
                    sweepLine(prev, p, v.Ap);
                    prev = p;
                }
            }
            break;
        }
        default: break;
    }
}

void Renderer::sweepLine(Pt a, Pt b, const std::vector<Pt>& ap) {
    std::vector<Pt> q;
    q.reserve(2 * ap.size());
    for (auto& d : ap) {
        q.push_back(M.Apply(a + d));
        q.push_back(M.Apply(b + d));
    }
    auto h = gerber::ConvexHull(q);
    pts.clear();
    for (auto& p : h) {
        pts.push_back(p.X);
        pts.push_back(p.Y);
    }
    R.Contour(pts);
}

void Renderer::capsule(double ax, double ay, double bx, double by, double hw) {
    double dx = bx - ax, dy = by - ay;
    double l = std::hypot(dx, dy);
    if (l < 1e-6) {
        circle(ax, ay, hw);
        return;
    }
    double nx = -dy / l, ny = dx / l;
    double phi = std::atan2(ny, nx);
    int n = SegCount(hw, kPi);
    pts.clear();
    pts.push_back(ax + nx * hw);
    pts.push_back(ay + ny * hw);
    for (int i = 0; i <= n; i++) {
        double a = phi - kPi * i / n;
        pts.push_back(bx + hw * std::cos(a));
        pts.push_back(by + hw * std::sin(a));
    }
    for (int i = 0; i <= n; i++) {
        double a = phi - kPi - kPi * i / n;
        pts.push_back(ax + hw * std::cos(a));
        pts.push_back(ay + hw * std::sin(a));
    }
    R.Contour(pts);
}

void Renderer::arcStroke(const gerber::Seg& sg, Pt off, double hw) {
    Pt c = M.Apply(sg.C + off), p0 = M.Apply(sg.P0 + off);
    double Rr = sg.R * PPM;
    double a0 = std::atan2(p0.Y - c.Y, p0.X - c.X);
    double sw = sg.Sweep * sgn;
    double a1 = a0 + sw;
    double sg1 = sw < 0 ? -1 : 1;
    double ro = Rr + hw, ri = std::max(Rr - hw, 0.0);
    int n = SegCount(ro, sw), nc = SegCount(hw, kPi);
    pts.clear();
    for (int i = 0; i <= n; i++) {
        double a = a0 + sw * i / n;
        pts.push_back(c.X + ro * std::cos(a));
        pts.push_back(c.Y + ro * std::sin(a));
    }
    double ex = c.X + Rr * std::cos(a1), ey = c.Y + Rr * std::sin(a1);
    for (int i = 1; i < nc; i++) {
        double a = a1 + sg1 * kPi * i / nc;
        pts.push_back(ex + hw * std::cos(a));
        pts.push_back(ey + hw * std::sin(a));
    }
    for (int i = n; i >= 0; i--) {
        double a = a0 + sw * i / n;
        pts.push_back(c.X + ri * std::cos(a));
        pts.push_back(c.Y + ri * std::sin(a));
    }
    double sx = c.X + Rr * std::cos(a0), sy = c.Y + Rr * std::sin(a0);
    for (int i = 1; i < nc; i++) {
        double a = a0 + kPi + sg1 * kPi * i / nc;
        pts.push_back(sx + hw * std::cos(a));
        pts.push_back(sy + hw * std::sin(a));
    }
    R.Contour(pts);
}

// Edges of a stroke chain without the internal joint caps (outline mode).
void Renderer::outlineStroke(const gerber::Stroke& v, Pt off, double hw) {
    const double lw = 1.1;
    size_t n = v.Segs.size();
    auto cap = [&](Pt c, double dir) {  // half circle around c facing dir (screen angle)
        int k = SegCount(hw, kPi);
        double px = c.X + hw * std::cos(dir - kPi / 2), py = c.Y + hw * std::sin(dir - kPi / 2);
        for (int i = 1; i <= k; i++) {
            double a = dir - kPi / 2 + kPi * i / k;
            double x = c.X + hw * std::cos(a), y = c.Y + hw * std::sin(a);
            R.Line(px, py, x, y, lw);
            px = x;
            py = y;
        }
    };
    for (size_t i = 0; i < n; i++) {
        const gerber::Seg& sg = v.Segs[i];
        std::vector<Pt> p;  // centre line sampled in screen space
        if (sg.Arc) {
            int k = SegCount(sg.R * PPM + hw, sg.Sweep);
            for (int j = 0; j <= k; j++) p.push_back(M.Apply(sg.PointAt(double(j) / k) + off));
        } else {
            p = {M.Apply(sg.P0 + off), M.Apply(sg.P1 + off)};
        }
        if (p.front().Dist(p.back()) < 1e-6 && !sg.Arc) {
            cap(p[0], 0);
            cap(p[0], kPi);
            continue;
        }
        for (size_t j = 0; j + 1 < p.size(); j++) {
            Pt a = p[j], b = p[j + 1];
            Pt d = b - a;
            double l = d.Len();
            if (l < 1e-9) continue;
            double nx = -d.Y / l * hw, ny = d.X / l * hw;
            R.Line(a.X + nx, a.Y + ny, b.X + nx, b.Y + ny, lw);
            R.Line(a.X - nx, a.Y - ny, b.X - nx, b.Y - ny, lw);
        }
        bool first = i == 0 || v.Segs[i - 1].P1.Dist(sg.P0) > 1e-9;
        bool last = i == n - 1 || v.Segs[i + 1].P0.Dist(sg.P1) > 1e-9;
        if (first) {
            Pt d = p[1] - p[0];
            cap(p[0], std::atan2(d.Y, d.X) + kPi);
        }
        if (last) {
            Pt d = p.back() - p[p.size() - 2];
            cap(p.back(), std::atan2(d.Y, d.X));
        }
    }
}

void LayerCoverage(const gerber::Layer& l, const View& v, bool outline, std::vector<uint8_t>& buf) {
    size_t n = (size_t)v.W * v.H;
    uint8_t fill = (l.Negative && !outline) ? 255 : 0;
    buf.assign(n, fill);
    Target t;
    t.Buf.swap(buf);
    t.Stride = v.W;
    t.X1 = v.W;
    t.Y1 = v.H;
    Renderer rd(v, outline);
    // world-space view rectangle for culling
    BBox vb;
    double cs[4][2] = {{0, 0}, {double(v.W), 0}, {0, double(v.H)}, {double(v.W), double(v.H)}};
    for (auto& c : cs) vb.Add(v.ToWorld(c[0], c[1]));
    vb = vb.Expand(2 / v.PPM);
    bool invert = l.Negative && !outline;
    for (auto& p : l.Prims) {
        const BBox& b = p.Box;
        if (b.MaxX < vb.MinX || b.MinX > vb.MaxX || b.MaxY < vb.MinY || b.MinY > vb.MaxY) continue;
        bool dark = outline ? true : (p.Dark != invert);
        rd.DrawShape(t, *p.shape, p.Off, dark, b);
    }
    buf.swap(t.Buf);
}

void PrimMask(const gerber::Prim& p, const View& v, std::vector<uint8_t>& buf) {
    buf.assign((size_t)v.W * v.H, 0);
    Target t;
    t.Buf.swap(buf);
    t.Stride = v.W;
    t.X1 = v.W;
    t.Y1 = v.H;
    Renderer rd(v, false);
    rd.DrawShape(t, *p.shape, p.Off, true, p.Box);
    buf.swap(t.Buf);
}

void Compose(Image& dst, Rect rect, RGBA bg, const std::vector<LayerPaint>& layers) {
    int w = rect.Dx(), h = rect.Dy();
    if (w <= 0 || h <= 0) return;
    int nw = (int)std::thread::hardware_concurrency();
    nw = std::max(1, std::min(nw, 16));
    std::vector<uint32_t> ops(layers.size());
    for (size_t i = 0; i < layers.size(); i++) ops[i] = (uint32_t)std::lround(layers[i].Opacity * 256);
    auto work = [&](int ya, int yb) {
        for (int y = ya; y < yb; y++) {
            uint8_t* row = dst.At(rect.X0, rect.Y0 + y);
            for (int x = 0; x < w; x++) {
                uint32_t r = bg.R, g = bg.G, b = bg.B;
                for (size_t i = 0; i < layers.size(); i++) {
                    uint32_t c = layers[i].Cov[(size_t)y * w + x];
                    if (c == 0) continue;
                    uint32_t a = c * ops[i] / 255;  // 0..256
                    const RGBA& lc = layers[i].Color;
                    r = (r * (256 - a) + uint32_t(lc.R) * a) >> 8;
                    g = (g * (256 - a) + uint32_t(lc.G) * a) >> 8;
                    b = (b * (256 - a) + uint32_t(lc.B) * a) >> 8;
                }
                uint8_t* o = row + x * 4;
                o[0] = uint8_t(r);
                o[1] = uint8_t(g);
                o[2] = uint8_t(b);
                o[3] = 255;
            }
        }
    };
    int band = (h + nw - 1) / nw;
    std::vector<std::thread> th;
    for (int k = 1; k < nw; k++) {
        int ya = k * band, yb = std::min((k + 1) * band, h);
        if (ya < yb) th.emplace_back(work, ya, yb);
    }
    work(0, std::min(band, h));
    for (auto& t : th) t.join();
}

}  // namespace render
