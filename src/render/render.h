// World->device views, primitive rendering and layer compositing.
#pragma once
#include <cstdint>
#include <vector>

#include "../gerber/layer.h"
#include "raster.h"

namespace render {

struct RGBA {
    uint8_t R = 0, G = 0, B = 0, A = 255;
    RGBA() = default;
    constexpr RGBA(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) : R(r), G(g), B(b), A(a) {}
    bool operator==(const RGBA& o) const { return R == o.R && G == o.G && B == o.B && A == o.A; }
    bool operator!=(const RGBA& o) const { return !(*this == o); }
};

// Integer rectangle [X0,X1)x[Y0,Y1) (semantics of Go's image.Rectangle).
struct Rect {
    int X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;
    Rect() = default;
    constexpr Rect(int x0, int y0, int x1, int y1) : X0(x0), Y0(y0), X1(x1), Y1(y1) {}
    int Dx() const { return X1 - X0; }
    int Dy() const { return Y1 - Y0; }
    bool Empty() const { return X0 >= X1 || Y0 >= Y1; }
    bool Contains(int x, int y) const { return x >= X0 && x < X1 && y >= Y0 && y < Y1; }
    Rect Intersect(const Rect& o) const {
        Rect r(X0 > o.X0 ? X0 : o.X0, Y0 > o.Y0 ? Y0 : o.Y0, X1 < o.X1 ? X1 : o.X1, Y1 < o.Y1 ? Y1 : o.Y1);
        return r.Empty() ? Rect() : r;
    }
    Rect Translate(int dx, int dy) const { return Rect(X0 + dx, Y0 + dy, X1 + dx, Y1 + dy); }
    // Shrinks by n on every side (grows when n is negative).
    Rect Inset(int n) const {
        Rect r(X0 + n, Y0 + n, X1 - n, Y1 - n);
        if (r.X0 > r.X1) r.X0 = r.X1 = (X0 + X1) / 2;
        if (r.Y0 > r.Y1) r.Y0 = r.Y1 = (Y0 + Y1) / 2;
        return r;
    }
    bool operator==(const Rect& o) const { return X0 == o.X0 && Y0 == o.Y0 && X1 == o.X1 && Y1 == o.Y1; }
};
// Canonical rectangle from two corners.
inline Rect RectFrom(int x0, int y0, int x1, int y1) {
    return Rect(x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, x0 < x1 ? x1 : x0, y0 < y1 ? y1 : y0);
}

// 32-bit RGBA image (R,G,B,A byte order, like Go's image.RGBA).
struct Image {
    int W = 0, H = 0, Stride = 0;
    std::vector<uint8_t> Pix;
    Image() = default;
    Image(int w, int h) { Resize(w, h); }
    void Resize(int w, int h) {
        W = w;
        H = h;
        Stride = w * 4;
        Pix.assign((size_t)Stride * h, 0);
    }
    uint8_t* At(int x, int y) { return &Pix[(size_t)y * Stride + x * 4]; }
    const uint8_t* At(int x, int y) const { return &Pix[(size_t)y * Stride + x * 4]; }
};

// Maps world millimetres to device pixels.
struct View {
    double CX = 0, CY = 0;  // world point at the canvas centre
    double PPM = 1;         // pixels per millimetre
    bool Mirror = false;    // view from bottom (X mirrored)
    int Rot = 0;            // quarter turns counter-clockwise
    int W = 0, H = 0;       // canvas size in pixels

    gerber::Affine Matrix() const;
    gerber::Pt ToScreen(gerber::Pt p) const { return Matrix().Apply(p); }
    gerber::Pt ToWorld(double x, double y) const;
};

// Draws shapes into coverage targets.
class Renderer {
public:
    Renderer(const View& v, bool outline);
    gerber::Affine M;
    double PPM;
    Raster R;

    void DrawPrim(Target& t, const gerber::Prim& p, bool invert);
    void DrawShape(Target& t, const gerber::Shape& s, gerber::Pt off, bool dark, gerber::BBox worldBox);

private:
    double sgn = 1;  // sign of the determinant (orientation flip)
    std::vector<double> pts;

    bool screenBox(const gerber::BBox& b, int& x0, int& y0, int& x1, int& y1) const;
    void circle(double cx, double cy, double r);
    void emit(const gerber::Shape& s, gerber::Pt off);
    void sweepLine(gerber::Pt a, gerber::Pt b, const std::vector<gerber::Pt>& ap);
    void capsule(double ax, double ay, double bx, double by, double hw);
    void arcStroke(const gerber::Seg& sg, gerber::Pt off, double hw);
    void outlineStroke(const gerber::Stroke& v, gerber::Pt off, double hw);
};

int SegCount(double rpx, double sweep);

// Renders a whole layer into an 8-bit coverage buffer of the view size.
void LayerCoverage(const gerber::Layer& l, const View& v, bool outline, std::vector<uint8_t>& buf);
// Renders a single primitive (for highlighting).
void PrimMask(const gerber::Prim& p, const View& v, std::vector<uint8_t>& buf);

struct LayerPaint {
    const uint8_t* Cov = nullptr;
    RGBA Color;
    double Opacity = 1;
};

// Blends layer coverages over a solid background into dst at rect (multi-threaded).
void Compose(Image& dst, Rect rect, RGBA bg, const std::vector<LayerPaint>& layers);

}  // namespace render
