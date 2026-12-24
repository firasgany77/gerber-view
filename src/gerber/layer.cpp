#include "layer.h"

#include <algorithm>

#include "../util/strutil.h"

namespace gerber {

void Layer::Warn(const std::string& s) {
    if (Warnings.size() >= 200) return;
    for (auto& w : Warnings)
        if (w == s) return;
    Warnings.push_back(s);
}

void Layer::Finish() {
    Box = BBox();
    for (auto& p : Prims) {
        p.UpdateBox();
        if (!p.Box.IsEmpty()) Box.AddBox(p.Box);
    }
}

std::map<Kind, int> Layer::Counts() const {
    std::map<Kind, int> m;
    for (auto& p : Prims) m[p.kind]++;
    return m;
}

std::vector<std::shared_ptr<Aperture>> Layer::ApertureList() const {
    std::vector<std::shared_ptr<Aperture>> out;
    for (auto& kv : Apertures) out.push_back(kv.second);  // std::map is already sorted
    return out;
}

std::vector<std::shared_ptr<DrillTool>> Layer::ToolList() const {
    std::vector<std::shared_ptr<DrillTool>> out;
    for (auto& kv : Tools) out.push_back(kv.second);
    return out;
}

std::string FmtMM(double v) { return su::Format("%.4f", v); }

std::string DescribeStd(const std::string& kind, std::vector<double> p) {
    while (p.size() < 2) p.push_back(0);
    std::vector<std::string> parts;
    for (double v : p) parts.push_back(FmtMM(v));
    if (kind == "C") {
        std::string s = "Circle \xC3\x98" + parts[0];
        if (p[1] > 0) s += " hole " + su::Join(std::vector<std::string>(parts.begin() + 1, parts.end()), "x");
        return s;
    }
    if (kind == "R") return "Rect " + parts[0] + " x " + parts[1];
    if (kind == "O") return "Obround " + parts[0] + " x " + parts[1];
    if (kind == "P") return su::Format("Polygon \xC3\x98%s, %d sides", parts[0].c_str(), (int)p[1]);
    return kind + " " + su::Join(parts, " ");
}

// An obround as a short round stroke.
ShapeP ObroundShape(double w, double h) {
    if (std::fabs(w - h) < 1e-9) return std::make_shared<Circle>(Pt(), w / 2);
    auto s = std::make_shared<Stroke>();
    Seg sg;
    if (w > h) {
        double d = (w - h) / 2;
        s->W = h;
        sg.P0 = {-d, 0};
        sg.P1 = {d, 0};
    } else {
        double d = (h - w) / 2;
        s->W = w;
        sg.P0 = {0, -d};
        sg.P1 = {0, d};
    }
    s->Segs.push_back(sg);
    return s;
}

// A convex outline of the aperture (for sweeping non-circular apertures along a draw).
std::vector<Pt> OutlinePoints(const ShapeP& s) {
    switch (s->Type()) {
        case ShapeType::Polygon: return static_cast<const Polygon*>(s.get())->Pts;
        case ShapeType::Circle: {
            auto c = static_cast<const Circle*>(s.get());
            return RegularPoly(c->C.X, c->C.Y, c->R * 2, 32, 0)->Pts;
        }
        case ShapeType::Stroke: {
            auto v = static_cast<const Stroke*>(s.get());
            std::vector<Pt> pts;
            for (auto& sg : v->Segs)
                for (Pt c : {sg.P0, sg.P1}) {
                    auto rp = RegularPoly(c.X, c.Y, v->W, 24, 0);
                    pts.insert(pts.end(), rp->Pts.begin(), rp->Pts.end());
                }
            return ConvexHull(pts);
        }
        case ShapeType::Composite: {
            auto v = static_cast<const Composite*>(s.get());
            std::vector<Pt> pts;
            for (auto& it : v->Items)
                if (it.Dark)
                    for (auto& p : OutlinePoints(it.shape)) pts.push_back(p + it.Off);
            return ConvexHull(pts);
        }
        default: break;
    }
    BBox b = s->Bounds();
    return {{b.MinX, b.MinY}, {b.MaxX, b.MinY}, {b.MaxX, b.MaxY}, {b.MinX, b.MaxY}};
}

// Splits "X12Y-3.5I2" into letter/value pairs.
std::vector<LetterVal> SplitLetters(const std::string& s) {
    std::vector<LetterVal> out;
    size_t i = 0;
    while (i < s.size()) {
        char c = s[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            size_t j = i + 1;
            while (j < s.size() && (su::IsDigit(s[j]) || s[j] == '.' || s[j] == '-' || s[j] == '+')) j++;
            out.push_back({char(c & ~0x20), s.substr(i + 1, j - i - 1)});
            i = j;
        } else {
            i++;
        }
    }
    return out;
}

std::string DrillFormat::String() const {
    return su::Format("%s %d:%d, %s", Metric ? "mm" : "inch", Int, Dec,
                      Zeros == 'T' ? "trailing zeros suppressed" : "leading zeros suppressed");
}

}  // namespace gerber
