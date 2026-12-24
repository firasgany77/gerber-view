// Text rendering (stb_truetype) and simple 2-D drawing helpers.
#pragma once
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../render/render.h"

namespace app {

using render::Image;
using render::Rect;
using render::RGBA;
using render::RectFrom;

// A rasterised font face at one pixel size, with a glyph cache. Thread-safe.
class Font {
public:
    int Ascent = 0;
    int Descent = 0;
    int Height = 0;

    // Advance width of s (UTF-8) in pixels.
    int Width(const std::string& s);
    // Shortens s with an ellipsis so it fits in w pixels.
    std::string Elide(const std::string& s, int w);
    // Replaces the middle of s with an ellipsis, keeping the (distinguishing) end visible.
    std::string ElideMiddle(const std::string& s, int w);
    // Draws s with its baseline at (x, y), clipped to clip. Returns the end x.
    int Draw(Image& dst, int x, int y, const std::string& s, RGBA c, Rect clip);

    struct Glyph {
        std::vector<uint8_t> mask;
        int x0 = 0, y0 = 0, w = 0, h = 0;  // bitmap box relative to the pen on the baseline
        int adv = 0;
    };

    struct Face;  // parsed TrueType data (shared between sizes)

private:
    friend std::shared_ptr<Font> LoadFont(const std::string& name, double px);
    std::shared_ptr<Face> face;
    double scale = 1;
    std::map<uint32_t, std::shared_ptr<Glyph>> cache;
    std::mutex mu;
    std::shared_ptr<Glyph> glyph(uint32_t r);
};

// name: "regular", "medium" or "mono".
std::shared_ptr<Font> LoadFont(const std::string& name, double px);

// Fonts used by the UI at a given scale.
struct Fonts {
    std::shared_ptr<Font> UI, Bold, Mono, Small;
};
std::shared_ptr<Fonts> NewFonts(double scale);

// ---- simple drawing helpers ----
void FillRect(Image& dst, Rect r, RGBA c);
void StrokeRect(Image& dst, Rect r, RGBA c, int w);
// Blends an 8-bit mask (stride mw) placed at (ox, oy) in colour c.
void BlendMask(Image& dst, const uint8_t* m, int mw, int mh, int ox, int oy, RGBA c, Rect clip);
inline constexpr RGBA Rgb(uint8_t r, uint8_t g, uint8_t b) { return RGBA(r, g, b, 255); }
inline RGBA WithAlpha(RGBA c, uint8_t a) {
    c.A = a;
    return c;
}

}  // namespace app
