// Anti-aliased signed-area scanline rasterizer (font-rs style).
#pragma once
#include <cstdint>
#include <vector>

namespace render {

// An 8-bit coverage buffer covering a device rectangle [X0,X1)x[Y0,Y1).
struct Target {
    std::vector<uint8_t> Buf;
    int Stride = 0;
    int X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;
    // Merges mask m (same coordinate space) into this target with the given polarity.
    void Apply(const Target& m, bool dark);
};

// Signed-area coverage accumulator. Contours of one primitive are normalised to
// the same orientation so overlapping parts union (|winding| clamped to 1).
class Raster {
public:
    bool Outline = false;

    // Prepares the accumulator for the device rectangle [x0,x1)x[y0,y1).
    void Reset(int x0, int y0, int x1, int y1);
    // Adds a closed contour given as x,y pairs in absolute device coords.
    void Contour(const double* pts, size_t n);
    void Contour(const std::vector<double>& pts) { Contour(pts.data(), pts.size() / 2); }
    // Adds a closed contour without normalising its orientation (opposite orientations cut holes).
    void ContourRaw(const std::vector<double>& pts);
    // Anti-aliased thick line segment (overlays).
    void Line(double ax, double ay, double bx, double by, double width) { edgeQuad(ax, ay, bx, by, width / 2); }
    // Accumulates the coverage into t (dark: union, clear: erase) and clears the accumulator.
    void Resolve(Target& t, bool dark);

private:
    std::vector<float> acc;
    int w = 0, h = 0, stride = 0, ox = 0, oy = 0;
    std::vector<int32_t> rmin, rmax;  // touched column span per row

    void edgeQuad(double ax, double ay, double bx, double by, double hw);
    void lineClipX(double x0, double y0, double x1, double y1);
    void raw(double x0, double y0, double x1, double y1);
};

}  // namespace render
