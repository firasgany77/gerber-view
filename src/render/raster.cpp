#include "raster.h"

#include <algorithm>
#include <cmath>

namespace render {

static inline double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

void Raster::Reset(int x0, int y0, int x1, int y1) {
    ox = x0;
    oy = y0;
    w = x1 - x0;
    h = y1 - y0;
    stride = w + 2;
    size_t need = (size_t)stride * h;
    if (acc.size() < need) acc.resize(need, 0.f);
    if ((int)rmin.size() < h) {
        rmin.resize(h);
        rmax.resize(h);
    }
    for (int i = 0; i < h; i++) {
        rmin[i] = stride;
        rmax[i] = -1;
    }
}

void Raster::Contour(const double* pts, size_t n) {
    if (n < 2) return;
    if (Outline) {
        for (size_t i = 0; i < n; i++) {
            size_t j = (i + 1) % n;
            edgeQuad(pts[2 * i], pts[2 * i + 1], pts[2 * j], pts[2 * j + 1], 0.55);
        }
        return;
    }
    double area = 0;
    for (size_t i = 0; i < n; i++) {
        size_t j = (i + 1) % n;
        area += pts[2 * i] * pts[2 * j + 1] - pts[2 * j] * pts[2 * i + 1];
    }
    double fx = ox, fy = oy;
    if (area >= 0) {
        for (size_t i = 0; i < n; i++) {
            size_t j = (i + 1) % n;
            lineClipX(pts[2 * i] - fx, pts[2 * i + 1] - fy, pts[2 * j] - fx, pts[2 * j + 1] - fy);
        }
    } else {
        for (long i = (long)n - 1; i >= 0; i--) {
            size_t j = (i + n - 1) % n;
            lineClipX(pts[2 * i] - fx, pts[2 * i + 1] - fy, pts[2 * j] - fx, pts[2 * j + 1] - fy);
        }
    }
}

void Raster::ContourRaw(const std::vector<double>& pts) {
    size_t n = pts.size() / 2;
    double fx = ox, fy = oy;
    for (size_t i = 0; i < n; i++) {
        size_t j = (i + 1) % n;
        lineClipX(pts[2 * i] - fx, pts[2 * i + 1] - fy, pts[2 * j] - fx, pts[2 * j + 1] - fy);
    }
}

void Raster::edgeQuad(double ax, double ay, double bx, double by, double hw) {
    double dx = bx - ax, dy = by - ay;
    double l = std::hypot(dx, dy);
    if (l < 1e-9) return;
    double nx = -dy / l * hw, ny = dx / l * hw;
    double ex = dx / l * hw, ey = dy / l * hw;
    double q[8] = {ax - ex + nx, ay - ey + ny, bx + ex + nx, by + ey + ny,
                   bx + ex - nx, by + ey - ny, ax - ex - nx, ay - ey - ny};
    bool save = Outline;
    Outline = false;
    Contour(q, 4);
    Outline = save;
}

void Raster::lineClipX(double x0, double y0, double x1, double y1) {
    double W = w;
    if ((x0 < 0 && x1 > 0) || (x0 > 0 && x1 < 0)) {
        double t = -x0 / (x1 - x0);
        double ym = y0 + t * (y1 - y0);
        lineClipX(x0, y0, 0, ym);
        lineClipX(0, ym, x1, y1);
        return;
    }
    if ((x0 < W && x1 > W) || (x0 > W && x1 < W)) {
        double t = (W - x0) / (x1 - x0);
        double ym = y0 + t * (y1 - y0);
        lineClipX(x0, y0, W, ym);
        lineClipX(W, ym, x1, y1);
        return;
    }
    raw(clampd(x0, 0, W), y0, clampd(x1, 0, W), y1);
}

void Raster::raw(double x0, double y0, double x1, double y1) {
    if (y0 == y1 || std::isnan(y0) || std::isnan(y1) || std::isnan(x0) || std::isnan(x1)) return;
    float dir = 1;
    if (y0 > y1) {
        dir = -1;
        std::swap(x0, x1);
        std::swap(y0, y1);
    }
    double H = h, W = w;
    if (y1 <= 0 || y0 >= H) return;
    double dxdy = (x1 - x0) / (y1 - y0);
    double x = x0;
    if (y0 < 0) {
        x -= y0 * dxdy;
        y0 = 0;
    }
    if (y1 > H) y1 = H;
    float* a = acc.data();
    int yend = (int)std::ceil(y1);
    for (int y = (int)y0; y < yend; y++) {
        size_t ls = (size_t)y * stride;
        double dy = std::min(double(y + 1), y1) - std::max(double(y), y0);
        double xnext = x + dxdy * dy;
        x = clampd(x, 0, W);
        xnext = clampd(xnext, 0, W);
        float d = float(dy) * dir;
        double xa = x, xb = xnext;
        if (xa > xb) std::swap(xa, xb);
        double x0floor = std::floor(xa);
        int x0i = (int)x0floor;
        double x1ceil = std::ceil(xb);
        int x1i = (int)x1ceil;
        if (x0i < rmin[y]) rmin[y] = x0i;
        if (x1i + 1 > rmax[y]) rmax[y] = x1i + 1;
        if (x1i <= x0i + 1) {
            float xmf = float(0.5 * (x + xnext) - x0floor);
            a[ls + x0i] += d - d * xmf;
            a[ls + x0i + 1] += d * xmf;
        } else {
            float s = float(1 / (xb - xa));
            float x0f = float(xa - x0floor);
            float a0 = 0.5f * s * (1 - x0f) * (1 - x0f);
            float x1f = float(xb - x1ceil + 1);
            float am = 0.5f * s * x1f * x1f;
            a[ls + x0i] += d * a0;
            if (x1i == x0i + 2) {
                a[ls + x0i + 1] += d * (1 - a0 - am);
            } else {
                float a1 = s * (1.5f - x0f);
                a[ls + x0i + 1] += d * (a1 - a0);
                for (int xi = x0i + 2; xi < x1i - 1; xi++) a[ls + xi] += d * s;
                float a2 = a1 + float(x1i - x0i - 3) * s;
                a[ls + x1i - 1] += d * (1 - a2 - am);
            }
            a[ls + x1i] += d * am;
        }
        x = xnext;
    }
}

void Raster::Resolve(Target& t, bool dark) {
    for (int y = 0; y < h; y++) {
        int lo = rmin[y], hi = rmax[y];
        if (hi < 0) continue;  // row untouched: accumulator already zero
        if (hi >= stride) hi = stride - 1;
        float* row = acc.data() + (size_t)y * stride;
        int dy = oy + y;
        if (dy < t.Y0 || dy >= t.Y1) {
            for (int i = lo; i <= hi; i++) row[i] = 0;
            continue;
        }
        long base = (long)(dy - t.Y0) * t.Stride - t.X0;
        float av = 0;
        int end = std::min(hi, w - 1);
        for (int x = lo; x <= end; x++) {
            av += row[x];
            row[x] = 0;
            float v = av < 0 ? -av : av;
            if (v < 0.002f) continue;
            if (v > 1) v = 1;
            int dx = ox + x;
            if (dx < t.X0 || dx >= t.X1) continue;
            uint32_t c = uint32_t(v * 255 + 0.5f);
            uint8_t& p = t.Buf[base + dx];
            if (dark) p = uint8_t(uint32_t(p) + (c * (255 - uint32_t(p)) + 127) / 255);
            else p = uint8_t(uint32_t(p) - (c * uint32_t(p) + 127) / 255);
        }
        for (int i = std::max(end + 1, lo); i <= hi; i++) row[i] = 0;
    }
}

void Target::Apply(const Target& m, bool dark) {
    int x0 = std::max(X0, m.X0), y0 = std::max(Y0, m.Y0);
    int x1 = std::min(X1, m.X1), y1 = std::min(Y1, m.Y1);
    if (x1 <= x0) return;
    for (int y = y0; y < y1; y++) {
        const uint8_t* src = m.Buf.data() + (size_t)(y - m.Y0) * m.Stride + (x0 - m.X0);
        uint8_t* dst = Buf.data() + (size_t)(y - Y0) * Stride + (x0 - X0);
        for (int i = 0; i < x1 - x0; i++) {
            uint32_t c = src[i];
            if (c == 0) continue;
            uint32_t p = dst[i];
            dst[i] = dark ? uint8_t(p + (c * (255 - p) + 127) / 255) : uint8_t(p - (c * p + 127) / 255);
        }
    }
}

}  // namespace render
