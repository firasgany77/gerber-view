#include "text.h"

#include <cmath>

#include "../util/strutil.h"
#include "fonts_data.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../../third_party/stb_truetype.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace app {

struct Font::Face {
    stbtt_fontinfo info;
};

static std::shared_ptr<Font::Face> parsedFace(const std::string& name) {
    static std::mutex mu;
    static std::map<std::string, std::shared_ptr<Font::Face>> faces;
    std::lock_guard<std::mutex> lk(mu);
    auto it = faces.find(name);
    if (it != faces.end()) return it->second;
    const unsigned char* data = kGoRegular;
    if (name == "medium") data = kGoMedium;
    else if (name == "mono") data = kGoMono;
    auto f = std::make_shared<Font::Face>();
    stbtt_InitFont(&f->info, data, stbtt_GetFontOffsetForIndex(data, 0));
    faces[name] = f;
    return f;
}

std::shared_ptr<Font> LoadFont(const std::string& name, double px) {
    auto f = std::make_shared<Font>();
    f->face = parsedFace(name);
    // px is the em size (like Go's opentype face with Size=px at 72 DPI)
    f->scale = stbtt_ScaleForMappingEmToPixels(&f->face->info, (float)px);
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&f->face->info, &asc, &desc, &gap);
    f->Ascent = (int)std::ceil(asc * f->scale);
    f->Descent = (int)std::ceil(-desc * f->scale);
    f->Height = (int)std::ceil((asc - desc + gap) * f->scale);
    return f;
}

std::shared_ptr<Fonts> NewFonts(double scale) {
    double px = std::round(13 * scale);
    auto f = std::make_shared<Fonts>();
    f->UI = LoadFont("regular", px);
    f->Bold = LoadFont("medium", px);
    f->Mono = LoadFont("mono", std::round(12.5 * scale));
    f->Small = LoadFont("regular", std::round(11 * scale));
    return f;
}

std::shared_ptr<Font::Glyph> Font::glyph(uint32_t r) {
    {
        std::lock_guard<std::mutex> lk(mu);
        auto it = cache.find(r);
        if (it != cache.end()) return it->second;
    }
    auto g = std::make_shared<Glyph>();
    const stbtt_fontinfo* info = &face->info;
    int gi = stbtt_FindGlyphIndex(info, (int)r);
    if (gi == 0 && r != '?' && r != ' ' && r != '\t') {
        auto q = glyph('?');
        std::lock_guard<std::mutex> lk(mu);
        cache[r] = q;
        return q;
    }
    int adv, lsb;
    stbtt_GetGlyphHMetrics(info, gi, &adv, &lsb);
    g->adv = (int)std::lround(adv * scale);
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBox(info, gi, (float)scale, (float)scale, &x0, &y0, &x1, &y1);
    if (x1 > x0 && y1 > y0) {
        g->x0 = x0;
        g->y0 = y0;
        g->w = x1 - x0;
        g->h = y1 - y0;
        g->mask.assign((size_t)g->w * g->h, 0);
        stbtt_MakeGlyphBitmap(info, g->mask.data(), g->w, g->h, g->w, (float)scale, (float)scale, gi);
    }
    std::lock_guard<std::mutex> lk(mu);
    cache[r] = g;
    return g;
}

int Font::Width(const std::string& s) {
    int w = 0;
    for (uint32_t r : su::Runes(s)) w += glyph(r)->adv;
    return w;
}

static const char* kEll = "\xE2\x80\xA6";  // …

std::string Font::Elide(const std::string& s, int w) {
    if (Width(s) <= w) return s;
    auto rs = su::Runes(s);
    int ell = Width(kEll), tot = 0;
    for (size_t i = 0; i < rs.size(); i++) {
        int a = glyph(rs[i])->adv;
        if (tot + a + ell > w) return su::FromRunes(rs, 0, i) + kEll;
        tot += a;
    }
    return s;
}

std::string Font::ElideMiddle(const std::string& s, int w) {
    if (Width(s) <= w) return s;
    auto rs = su::Runes(s);
    size_t keepEnd = rs.size() / 2;
    while (keepEnd > 0) {
        std::string end = su::FromRunes(rs, rs.size() - keepEnd, rs.size());
        int avail = w - Width(kEll) - Width(end);
        if (avail >= Width(su::FromRunes(rs, 0, std::min<size_t>(4, rs.size())))) {
            // fill the start as far as it fits
            size_t start = 0;
            int tot = 0;
            while (start < rs.size() - keepEnd) {
                int a = glyph(rs[start])->adv;
                if (tot + a > avail) break;
                tot += a;
                start++;
            }
            return su::FromRunes(rs, 0, start) + kEll + end;
        }
        keepEnd--;
    }
    return Elide(s, w);
}

int Font::Draw(Image& dst, int x, int y, const std::string& s, RGBA c, Rect clip) {
    clip = clip.Intersect(Rect(0, 0, dst.W, dst.H));
    for (uint32_t r : su::Runes(s)) {
        auto g = glyph(r);
        if (!g->mask.empty()) BlendMask(dst, g->mask.data(), g->w, g->h, x + g->x0, y + g->y0, c, clip);
        x += g->adv;
    }
    return x;
}

void BlendMask(Image& dst, const uint8_t* m, int mw, int mh, int ox, int oy, RGBA c, Rect clip) {
    Rect r = Rect(ox, oy, ox + mw, oy + mh).Intersect(clip).Intersect(Rect(0, 0, dst.W, dst.H));
    if (r.Empty()) return;
    uint32_t ca = c.A;
    for (int y = r.Y0; y < r.Y1; y++) {
        const uint8_t* mrow = m + (size_t)(y - oy) * mw;
        uint8_t* drow = dst.At(0, y);
        for (int x = r.X0; x < r.X1; x++) {
            uint32_t a = uint32_t(mrow[x - ox]) * ca / 255;
            if (a == 0) continue;
            uint8_t* p = drow + x * 4;
            p[0] = uint8_t((uint32_t(p[0]) * (255 - a) + uint32_t(c.R) * a) / 255);
            p[1] = uint8_t((uint32_t(p[1]) * (255 - a) + uint32_t(c.G) * a) / 255);
            p[2] = uint8_t((uint32_t(p[2]) * (255 - a) + uint32_t(c.B) * a) / 255);
            p[3] = 255;
        }
    }
}

void FillRect(Image& dst, Rect r, RGBA c) {
    r = r.Intersect(Rect(0, 0, dst.W, dst.H));
    if (r.Empty()) return;
    if (c.A == 255) {
        for (int y = r.Y0; y < r.Y1; y++) {
            uint8_t* p = dst.At(r.X0, y);
            for (int x = 0; x < r.Dx(); x++, p += 4) {
                p[0] = c.R;
                p[1] = c.G;
                p[2] = c.B;
                p[3] = 255;
            }
        }
        return;
    }
    uint32_t a = c.A;
    for (int y = r.Y0; y < r.Y1; y++) {
        uint8_t* p = dst.At(r.X0, y);
        for (int x = 0; x < r.Dx(); x++, p += 4) {
            p[0] = uint8_t((uint32_t(p[0]) * (255 - a) + uint32_t(c.R) * a) / 255);
            p[1] = uint8_t((uint32_t(p[1]) * (255 - a) + uint32_t(c.G) * a) / 255);
            p[2] = uint8_t((uint32_t(p[2]) * (255 - a) + uint32_t(c.B) * a) / 255);
            p[3] = 255;
        }
    }
}

void StrokeRect(Image& dst, Rect r, RGBA c, int w) {
    FillRect(dst, Rect(r.X0, r.Y0, r.X1, r.Y0 + w), c);
    FillRect(dst, Rect(r.X0, r.Y1 - w, r.X1, r.Y1), c);
    FillRect(dst, Rect(r.X0, r.Y0 + w, r.X0 + w, r.Y1 - w), c);
    FillRect(dst, Rect(r.X1 - w, r.Y0 + w, r.X1, r.Y1 - w), c);
}

}  // namespace app
