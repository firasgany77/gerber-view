#include "geom.h"

#include <algorithm>

namespace gerber {

BBox Polygon::Bounds() const {
    if (!boxValid) {
        BBox b;
        for (auto& q : Pts) b.Add(q);
        box = b;
        boxValid = true;
    }
    return box;
}

double Polygon::Area() const {
    double a = 0;
    size_t n = Pts.size();
    for (size_t i = 0; i < n; i++) {
        size_t j = (i + 1) % n;
        a += Pts[i].X * Pts[j].Y - Pts[j].X * Pts[i].Y;
    }
    return std::fabs(a / 2);
}

bool AngleInSweep(double a, double a0, double sweep) {
    if (std::fabs(sweep) >= 2 * kPi - 1e-9) return true;
    double d = a - a0;
    if (sweep >= 0) {
        d = std::fmod(d, 2 * kPi);
        if (d < 0) d += 2 * kPi;
        return d <= sweep;
    }
    d = std::fmod(-d, 2 * kPi);
    if (d < 0) d += 2 * kPi;
    return d <= -sweep;
}

BBox Seg::Bounds() const {
    BBox b;
    b.Add(P0);
    b.Add(P1);
    if (Arc) {
        // add axis extreme points that lie within the sweep
        for (int k = 0; k < 4; k++) {
            double ang = k * kPi / 2;
            if (AngleInSweep(ang, A0, Sweep)) b.Add({C.X + R * std::cos(ang), C.Y + R * std::sin(ang)});
        }
    }
    return b;
}

BBox Stroke::Bounds() const {
    BBox b;
    for (auto& s : Segs) b.AddBox(s.Bounds());
    return b.Expand(W / 2);
}

BBox Sweep::Bounds() const {
    BBox b, ab;
    for (auto& p : Ap) ab.Add(p);
    for (auto& s : Segs) {
        BBox sb = s.Bounds();
        if (sb.IsEmpty() || ab.IsEmpty()) continue;
        b.AddBox(BBox(sb.MinX + ab.MinX, sb.MinY + ab.MinY, sb.MaxX + ab.MaxX, sb.MaxY + ab.MaxY));
    }
    return b;
}

BBox Composite::Bounds() const {
    if (!boxValid) {
        BBox b;
        for (auto& it : Items)
            if (it.Dark) b.AddBox(it.shape->Bounds().Offset(it.Off));
        box = b;
        boxValid = true;
    }
    return box;
}

bool Composite::HasClear() const {
    for (auto& it : Items) {
        if (!it.Dark) return true;
        if (it.shape->Type() == ShapeType::Composite && static_cast<const Composite*>(it.shape.get())->HasClear())
            return true;
    }
    return false;
}

const char* KindName(Kind k) {
    switch (k) {
        case Kind::Flash: return "Flash (pad)";
        case Kind::Track: return "Track";
        case Kind::Region: return "Region (polygon)";
        case Kind::Drill: return "Drill hole";
        case Kind::Slot: return "Slot / route";
    }
    return "?";
}

Affine RotateAffine(double deg) {
    double s = std::sin(deg * kPi / 180), c = std::cos(deg * kPi / 180);
    Affine a;
    a.A = c; a.B = s; a.C = -s; a.D = c;
    return a;
}

static std::vector<Seg> transformSegs(const std::vector<Seg>& segs, const Affine& m) {
    std::vector<Seg> out(segs.size());
    double sc = std::sqrt(std::fabs(m.Det()));
    for (size_t i = 0; i < segs.size(); i++) {
        const Seg& s = segs[i];
        Seg n;
        n.Arc = s.Arc;
        n.P0 = m.Apply(s.P0);
        n.P1 = m.Apply(s.P1);
        if (s.Arc) {
            n.C = m.Apply(s.C);
            n.R = s.R * sc;
            Pt d = n.P0 - n.C;
            n.A0 = std::atan2(d.Y, d.X);
            n.Sweep = m.Det() < 0 ? -s.Sweep : s.Sweep;
        }
        out[i] = n;
    }
    return out;
}

// Returns a transformed deep copy of s.
ShapeP TransformShape(const ShapeP& s, const Affine& m) {
    double sc = std::sqrt(std::fabs(m.Det()));
    switch (s->Type()) {
        case ShapeType::Circle: {
            auto v = static_cast<const Circle*>(s.get());
            return std::make_shared<Circle>(m.Apply(v->C), v->R * sc);
        }
        case ShapeType::Polygon: {
            auto v = static_cast<const Polygon*>(s.get());
            std::vector<Pt> pts(v->Pts.size());
            for (size_t i = 0; i < pts.size(); i++) pts[i] = m.Apply(v->Pts[i]);
            return std::make_shared<Polygon>(std::move(pts));
        }
        case ShapeType::Stroke: {
            auto v = static_cast<const Stroke*>(s.get());
            auto r = std::make_shared<Stroke>();
            r->Segs = transformSegs(v->Segs, m);
            r->W = v->W * sc;
            return r;
        }
        case ShapeType::Sweep: {
            auto v = static_cast<const Sweep*>(s.get());
            auto r = std::make_shared<Sweep>();
            r->Segs = transformSegs(v->Segs, m);
            r->Ap.resize(v->Ap.size());
            for (size_t i = 0; i < v->Ap.size(); i++) r->Ap[i] = m.Linear(v->Ap[i]);
            return r;
        }
        case ShapeType::Composite: {
            auto v = static_cast<const Composite*>(s.get());
            auto r = std::make_shared<Composite>();
            Affine lin = m;
            lin.E = lin.F = 0;
            for (auto& it : v->Items) {
                Prim np = it;
                np.shape = TransformShape(it.shape, lin);
                np.Off = m.Apply(it.Off);
                np.UpdateBox();
                r->Items.push_back(std::move(np));
            }
            return r;
        }
    }
    return s;
}

// Discretises an arc into points (both end points included) with chord error below tol.
std::vector<Pt> ArcPoints(Pt c, double r, double a0, double sweep, double tol) {
    int n = 1;
    if (r > tol) {
        double step = 2 * std::acos(1 - tol / r);
        if (step > 0) n = (int)std::ceil(std::fabs(sweep) / step);
    }
    if (n < 2) n = 2;
    if (n > 2000) n = 2000;
    std::vector<Pt> pts(n + 1);
    for (int i = 0; i <= n; i++) {
        double a = a0 + sweep * i / n;
        pts[i] = {c.X + r * std::cos(a), c.Y + r * std::sin(a)};
    }
    return pts;
}

std::shared_ptr<Polygon> RectPoly(double cx, double cy, double w, double h, double rot) {
    double hw = w / 2, hh = h / 2;
    std::vector<Pt> pts = {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}};
    for (auto& p : pts) p = (p + Pt(cx, cy)).Rot(rot);
    return std::make_shared<Polygon>(std::move(pts));
}

std::shared_ptr<Polygon> RegularPoly(double cx, double cy, double dia, int n, double rot) {
    if (n < 3) n = 3;
    std::vector<Pt> pts(n);
    for (int i = 0; i < n; i++) {
        double a = (rot + 360.0 * i / n) * kPi / 180;
        pts[i] = {cx + dia / 2 * std::cos(a), cy + dia / 2 * std::sin(a)};
    }
    return std::make_shared<Polygon>(std::move(pts));
}

// Convex hull (counter-clockwise), Andrew's monotone chain.
std::vector<Pt> ConvexHull(const std::vector<Pt>& pts) {
    size_t n = pts.size();
    if (n < 3) return pts;
    std::vector<Pt> p = pts;
    std::stable_sort(p.begin(), p.end(), [](Pt a, Pt b) { return a.X < b.X || (a.X == b.X && a.Y < b.Y); });
    auto cross = [](Pt o, Pt a, Pt b) { return (a.X - o.X) * (b.Y - o.Y) - (a.Y - o.Y) * (b.X - o.X); };
    std::vector<Pt> h;
    h.reserve(2 * n);
    for (size_t i = 0; i < n; i++) {
        while (h.size() >= 2 && cross(h[h.size() - 2], h.back(), p[i]) <= 0) h.pop_back();
        h.push_back(p[i]);
    }
    size_t lo = h.size() + 1;
    for (int i = (int)n - 2; i >= 0; i--) {
        while (h.size() >= lo && cross(h[h.size() - 2], h.back(), p[i]) <= 0) h.pop_back();
        h.push_back(p[i]);
    }
    h.pop_back();
    return h;
}

}  // namespace gerber
