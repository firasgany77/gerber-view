// Geometry primitives for Gerber / Excellon data (millimetres, Y up).
#pragma once
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace gerber {

constexpr double kPi = 3.14159265358979323846;

struct Pt {
    double X = 0, Y = 0;
    Pt() = default;
    Pt(double x, double y) : X(x), Y(y) {}
    Pt operator+(Pt q) const { return {X + q.X, Y + q.Y}; }
    Pt operator-(Pt q) const { return {X - q.X, Y - q.Y}; }
    Pt operator*(double s) const { return {X * s, Y * s}; }
    bool operator==(Pt q) const { return X == q.X && Y == q.Y; }
    bool operator!=(Pt q) const { return !(*this == q); }
    double Len() const { return std::hypot(X, Y); }
    double Dist(Pt q) const { return std::hypot(X - q.X, Y - q.Y); }
    // rotate counter-clockwise about the origin
    Pt Rot(double deg) const {
        if (deg == 0) return *this;
        double s = std::sin(deg * kPi / 180), c = std::cos(deg * kPi / 180);
        return {X * c - Y * s, X * s + Y * c};
    }
};

struct BBox {
    double MinX = std::numeric_limits<double>::infinity();
    double MinY = std::numeric_limits<double>::infinity();
    double MaxX = -std::numeric_limits<double>::infinity();
    double MaxY = -std::numeric_limits<double>::infinity();
    BBox() = default;
    BBox(double a, double b, double c, double d) : MinX(a), MinY(b), MaxX(c), MaxY(d) {}
    static BBox Empty() { return BBox(); }
    bool IsEmpty() const { return MinX > MaxX || MinY > MaxY; }
    void Add(Pt p) {
        if (p.X < MinX) MinX = p.X;
        if (p.X > MaxX) MaxX = p.X;
        if (p.Y < MinY) MinY = p.Y;
        if (p.Y > MaxY) MaxY = p.Y;
    }
    void AddBox(const BBox& o) {
        if (o.IsEmpty()) return;
        Add({o.MinX, o.MinY});
        Add({o.MaxX, o.MaxY});
    }
    BBox Expand(double d) const { return IsEmpty() ? *this : BBox(MinX - d, MinY - d, MaxX + d, MaxY + d); }
    BBox Offset(Pt p) const { return IsEmpty() ? *this : BBox(MinX + p.X, MinY + p.Y, MaxX + p.X, MaxY + p.Y); }
    double W() const { return MaxX - MinX; }
    double H() const { return MaxY - MinY; }
    Pt Center() const { return {(MinX + MaxX) / 2, (MinY + MaxY) / 2}; }
    bool Contains(Pt p) const { return p.X >= MinX && p.X <= MaxX && p.Y >= MinY && p.Y <= MaxY; }
    bool operator==(const BBox& o) const { return MinX == o.MinX && MinY == o.MinY && MaxX == o.MaxX && MaxY == o.MaxY; }
};

enum class ShapeType { Circle, Polygon, Stroke, Sweep, Composite };

struct Shape {
    virtual ~Shape() = default;
    virtual ShapeType Type() const = 0;
    virtual BBox Bounds() const = 0;
};
using ShapeP = std::shared_ptr<Shape>;

struct Circle : Shape {
    Pt C;
    double R = 0;
    Circle() = default;
    Circle(Pt c, double r) : C(c), R(r) {}
    ShapeType Type() const override { return ShapeType::Circle; }
    BBox Bounds() const override { return BBox(C.X - R, C.Y - R, C.X + R, C.Y + R); }
};

// A single closed contour, filled with the non-zero rule.
struct Polygon : Shape {
    std::vector<Pt> Pts;
    explicit Polygon(std::vector<Pt> p = {}) : Pts(std::move(p)) {}
    ShapeType Type() const override { return ShapeType::Polygon; }
    BBox Bounds() const override;
    double Area() const;
    mutable bool boxValid = false;
    mutable BBox box;
};

// A line or circular arc segment of a stroke.
struct Seg {
    bool Arc = false;
    Pt P0, P1;
    Pt C;              // arc centre
    double R = 0;      // arc radius
    double A0 = 0;     // start angle (rad)
    double Sweep = 0;  // signed sweep (rad), positive = counter-clockwise
    double Length() const { return Arc ? std::fabs(Sweep) * R : P0.Dist(P1); }
    Pt PointAt(double t) const {
        if (Arc) {
            double a = A0 + Sweep * t;
            return {C.X + R * std::cos(a), C.Y + R * std::sin(a)};
        }
        return {P0.X + (P1.X - P0.X) * t, P0.Y + (P1.Y - P0.Y) * t};
    }
    BBox Bounds() const;
};

bool AngleInSweep(double a, double a0, double sweep);

// A chain of segments drawn with a round aperture of width W.
struct Stroke : Shape {
    std::vector<Seg> Segs;
    double W = 0;
    ShapeType Type() const override { return ShapeType::Stroke; }
    BBox Bounds() const override;
};

// A chain of segments drawn with a non-round (convex polygon) aperture.
struct Sweep : Shape {
    std::vector<Seg> Segs;
    std::vector<Pt> Ap;  // convex aperture outline relative to its centre
    ShapeType Type() const override { return ShapeType::Sweep; }
    BBox Bounds() const override;
};

enum class Kind { Flash, Track, Region, Drill, Slot };
const char* KindName(Kind k);

// Gerber X2 object attributes (TO.*) attached to an object.
struct ObjAttr {
    std::string Net, Comp, Pin, PinName;
    std::map<std::string, std::string> Other;
};

// One graphical object of a layer.
struct Prim {
    ShapeP shape;
    Pt Off;            // translation applied to the shape
    bool Dark = true;  // polarity
    Kind kind = Kind::Flash;
    int D = 0;         // aperture D-code or drill tool number
    std::shared_ptr<ObjAttr> Attr;
    BBox Box;          // world bounding box (UpdateBox)
    void UpdateBox() { Box = shape->Bounds().Offset(Off); }
};

// Ordered dark/clear sub-objects; clear parts only erase within the composite.
struct Composite : Shape {
    std::vector<Prim> Items;
    ShapeType Type() const override { return ShapeType::Composite; }
    BBox Bounds() const override;
    bool HasClear() const;
    mutable bool boxValid = false;
    mutable BBox box;
};

// x' = A*x + C*y + E, y' = B*x + D*y + F
struct Affine {
    double A = 1, B = 0, C = 0, D = 1, E = 0, F = 0;
    static Affine Identity() { return {}; }
    Pt Apply(Pt p) const { return {A * p.X + C * p.Y + E, B * p.X + D * p.Y + F}; }
    Pt Linear(Pt p) const { return {A * p.X + C * p.Y, B * p.X + D * p.Y}; }
    double Det() const { return A * D - B * C; }
    bool IsIdentity() const { return A == 1 && B == 0 && C == 0 && D == 1 && E == 0 && F == 0; }
    // m.Mul(n): apply n first, then m
    Affine Mul(const Affine& n) const {
        Affine r;
        r.A = A * n.A + C * n.B;
        r.B = B * n.A + D * n.B;
        r.C = A * n.C + C * n.D;
        r.D = B * n.C + D * n.D;
        r.E = A * n.E + C * n.F + E;
        r.F = B * n.E + D * n.F + F;
        return r;
    }
    bool operator==(const Affine& o) const {
        return A == o.A && B == o.B && C == o.C && D == o.D && E == o.E && F == o.F;
    }
};
Affine RotateAffine(double deg);
inline Affine ScaleAffine(double sx, double sy) { Affine a; a.A = sx; a.D = sy; return a; }
inline Affine TranslateAffine(double dx, double dy) { Affine a; a.E = dx; a.F = dy; return a; }

ShapeP TransformShape(const ShapeP& s, const Affine& m);
std::vector<Pt> ArcPoints(Pt c, double r, double a0, double sweep, double tol);
std::shared_ptr<Polygon> RectPoly(double cx, double cy, double w, double h, double rot);
std::shared_ptr<Polygon> RegularPoly(double cx, double cy, double dia, int n, double rot);
std::vector<Pt> ConvexHull(const std::vector<Pt>& pts);

}  // namespace gerber
