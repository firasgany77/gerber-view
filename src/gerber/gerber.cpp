// RS-274X / X2 Gerber parser.
#include <cmath>
#include <map>
#include <set>

#include "../util/strutil.h"
#include "layer.h"
#include "macro.h"

namespace gerber {

namespace {

struct BlockCtx {
    int d;
    std::vector<Prim> prims;
};

std::string stripWS(const std::string& s) {
    std::string r;
    r.reserve(s.size());
    for (char c : s)
        if (c != '\r' && c != '\n' && c != '\t') r += c;
    return r;
}

std::pair<std::string, std::string> splitAttr(const std::string& s) {
    size_t k = s.find(',');
    if (k != std::string::npos) return {s.substr(0, k), s.substr(k + 1)};
    return {s, ""};
}

// Multiplies all values by sc except those at the given indices.
std::vector<double> scaledExcept(const std::vector<double>& v, double sc, std::set<size_t> skip = {}) {
    std::vector<double> out(v.size());
    for (size_t i = 0; i < v.size(); i++) out[i] = skip.count(i) ? v[i] : v[i] * sc;
    return out;
}

class GParser {
public:
    explicit GParser(Layer* l) : l(l) {}

    Layer* l;
    double scale = 25.4;  // file units -> mm
    bool unitSet = false;

    int intD = 2, decD = 4;
    bool omitTrailing = false;
    bool incremental = false;
    bool fsSet = false;

    std::map<std::string, std::shared_ptr<MacroDef>> macros;
    std::shared_ptr<Aperture> cur;

    double x = 0, y = 0;  // current point (mm, before image transform)
    int interp = 1;       // 1 linear, 2 cw, 3 ccw
    bool multiQuad = false;
    bool quadSet = false;
    bool dark = true;
    bool region = false;
    std::vector<Pt> contour;
    long strokeIdx = -1;  // index in prims of the stroke being extended
    int lastD = 0;

    bool lmX = false, lmY = false;
    double lr = 0, ls = 1;
    std::map<std::string, ShapeP> xfCache;

    std::map<std::string, std::string> objAttr;
    std::shared_ptr<ObjAttr> curAttr;
    std::map<std::string, std::string> apAttr;

    bool srOn = false;
    int srX = 1, srY = 1;
    double srI = 0, srJ = 0;
    size_t srStart = 0;
    std::vector<BlockCtx> blocks;
    std::vector<Prim> prims;

    // deprecated image parameters
    double ofA = 0, ofB = 0;
    double sfA = 1, sfB = 1;
    bool mirA = false, mirB = false;
    double ir = 0;
    bool swapAB = false;
    bool done = false;

    void warn(const std::string& s) { l->Warn(s); }

    void run(const std::string& data) {
        size_t n = data.size(), i = 0;
        while (i < n && !done) {
            char c = data[i];
            if (c == '%') {
                size_t j = i + 1;
                while (j < n && data[j] != '%') j++;
                extended(data.substr(i + 1, j - i - 1));
                i = j + 1;
            } else if (c == ' ' || c == '\r' || c == '\n' || c == '\t' || c == '*' || c == 0) {
                i++;
            } else {
                size_t j = i;
                while (j < n && data[j] != '*' && data[j] != '%') j++;
                std::string w = su::TrimSpace(data.substr(i, j - i));
                if (!w.empty()) word(w);
                if (j < n && data[j] == '*') j++;
                i = j;
            }
        }
    }

    void extended(std::string block) {
        block = su::TrimSpace(stripWS(block));
        if (block.empty()) return;
        if (su::HasPrefix(block, "AM")) {
            auto m = ParseMacro(block);
            macros[m->name] = m;
            return;
        }
        for (auto& c : su::Split(block, "*")) {
            std::string cmd = su::TrimSpace(c);
            if (!cmd.empty()) extCmd(cmd);
        }
    }

    void extCmd(const std::string& cmd) {
        if (cmd.size() < 2) return;
        std::string code = cmd.substr(0, 2), rest = cmd.substr(2);
        if (code == "FS") {
            fsSet = true;
            omitTrailing = su::HasPrefix(rest, "T");
            incremental = su::ContainsChar(rest.substr(0, std::min<size_t>(3, rest.size())), 'I');
            size_t k = rest.find('X');
            if (k != std::string::npos) {
                std::string d = rest.substr(k + 1);
                if (d.size() >= 2 && su::IsDigit(d[0]) && su::IsDigit(d[1])) {
                    intD = d[0] - '0';
                    decD = d[1] - '0';
                }
            }
        } else if (code == "MO") {
            unitSet = true;
            if (su::HasPrefix(rest, "MM")) {
                scale = 1;
                l->Units = "mm";
            } else {
                scale = 25.4;
                l->Units = "inch";
            }
        } else if (code == "AD") {
            defineAperture(rest);
        } else if (code == "LP") {
            endStroke();
            dark = !su::HasPrefix(rest, "C");
        } else if (code == "LM") {
            endStroke();
            lmX = su::ContainsChar(rest, 'X');
            lmY = su::ContainsChar(rest, 'Y');
        } else if (code == "LR") {
            endStroke();
            lr = su::Float(rest);
        } else if (code == "LS") {
            endStroke();
            double v;
            if (su::ParseFloat(rest, v) && v > 0) ls = v;
        } else if (code == "SR") {
            endStroke();
            endSR();
            int sx = 1, sy = 1;
            double si = 0, sj = 0;
            for (auto& kv : SplitLetters(rest)) {
                double v = su::Float(kv.val);
                switch (kv.letter) {
                    case 'X': sx = (int)v; break;
                    case 'Y': sy = (int)v; break;
                    case 'I': si = v; break;
                    case 'J': sj = v; break;
                }
            }
            if (sx < 1) sx = 1;
            if (sy < 1) sy = 1;
            if ((long long)sx * sy > 20000) {
                warn(su::Format("Step & repeat %dx%d is implausibly large - ignored", sx, sy));
                sx = sy = 1;
            }
            if (sx > 1 || sy > 1) {
                srOn = true;
                srX = sx;
                srY = sy;
                srI = si * scale;
                srJ = sj * scale;
                srStart = prims.size();
            }
        } else if (code == "AB") {
            endStroke();
            if (su::HasPrefix(rest, "D")) {
                BlockCtx b;
                b.d = su::Atoi(rest.substr(1));
                b.prims = std::move(prims);
                blocks.push_back(std::move(b));
                prims.clear();
            } else if (!blocks.empty()) {
                BlockCtx b = std::move(blocks.back());
                blocks.pop_back();
                auto comp = std::make_shared<Composite>();
                comp->Items = std::move(prims);
                for (auto& it : comp->Items) it.UpdateBox();
                prims = std::move(b.prims);
                auto ap = std::make_shared<Aperture>();
                ap->D = b.d;
                ap->Kind = "Block";
                ap->Desc = su::Format("Block aperture (%d objects)", (int)comp->Items.size());
                ap->shape = comp;
                ap->Func = apAttr[".AperFunction"];
                l->Apertures[b.d] = ap;
            }
        } else if (code == "TF") {
            auto kv = splitAttr(rest);
            l->FileAttrs[kv.first] = kv.second;
            if (kv.first == ".FileFunction") l->FileFunction = kv.second;
            if (kv.first == ".GenerationSoftware") l->Generator = kv.second;
        } else if (code == "TA") {
            auto kv = splitAttr(rest);
            apAttr[kv.first] = kv.second;
        } else if (code == "TO") {
            endStroke();
            auto kv = splitAttr(rest);
            objAttr[kv.first] = kv.second;
            curAttr.reset();
        } else if (code == "TD") {
            endStroke();
            std::string k = su::TrimSpace(rest);
            if (k.empty()) {
                objAttr.clear();
                apAttr.clear();
            } else {
                objAttr.erase(k);
                apAttr.erase(k);
            }
            curAttr.reset();
        } else if (code == "IP") {
            l->Negative = su::HasPrefix(rest, "NEG");
        } else if (code == "OF") {
            for (auto& kv : SplitLetters(rest)) {
                double v = su::Float(kv.val);
                if (kv.letter == 'A') ofA = v;
                else if (kv.letter == 'B') ofB = v;
            }
        } else if (code == "SF") {
            for (auto& kv : SplitLetters(rest)) {
                double v = su::Float(kv.val);
                if (v == 0) continue;
                if (kv.letter == 'A') sfA = v;
                else if (kv.letter == 'B') sfB = v;
            }
        } else if (code == "MI") {
            for (auto& kv : SplitLetters(rest)) {
                if (kv.letter == 'A') mirA = kv.val == "1";
                else if (kv.letter == 'B') mirB = kv.val == "1";
            }
        } else if (code == "IR") {
            ir = su::Float(rest);
        } else if (code == "AS") {
            swapAB = su::HasPrefix(rest, "AY");
        } else if (code == "KO") {
            warn("Knockout (KO) command is not supported and was ignored");
        } else if (code == "IN" || code == "LN" || code == "IJ" || code == "IO" || code == "IC" || code == "SM" ||
                   code == "PF" || code == "IF") {
            // image name / layer name / obsolete: ignore
        } else {
            // some writers wrap ordinary word commands in % ... %
            char c = cmd[0];
            if (c == 'G' || c == 'D' || c == 'X' || c == 'Y' || c == 'M') word(cmd);
        }
    }

    void defineAperture(const std::string& s) {
        // s = "D10C,0.5X0.2" or "D11MACRONAME,1.2X3"
        if (s.size() < 2 || s[0] != 'D') {
            warn("Bad aperture definition: AD" + s);
            return;
        }
        size_t j = 1;
        while (j < s.size() && su::IsDigit(s[j])) j++;
        bool ok;
        int d = su::Atoi(s.substr(1, j - 1), &ok);
        if (!ok) {
            warn("Bad aperture definition: AD" + s);
            return;
        }
        std::string rest = s.substr(j), name = rest, args;
        size_t k = rest.find(',');
        if (k != std::string::npos) {
            name = rest.substr(0, k);
            args = rest.substr(k + 1);
        }
        std::vector<double> params;
        if (!args.empty()) {
            for (auto& a : su::Split(args, "X")) {
                double v;
                if (!su::ParseFloat(su::TrimSpace(a), v))
                    warn(su::Format("Bad aperture parameter in D%d: \"%s\"", d, a.c_str()));
                params.push_back(v);
            }
        }
        auto ap = std::make_shared<Aperture>();
        ap->D = d;
        ap->Kind = name;
        ap->Func = apAttr[".AperFunction"];
        double sc = scale;
        auto mm = [&](size_t i) { return i < params.size() ? params[i] * sc : 0.0; };
        ShapeP shape;
        int holeIdx = -1;
        if (name == "C") {
            shape = std::make_shared<Circle>(Pt(), mm(0) / 2);
            ap->Round = true;
            ap->Dia = mm(0);
            holeIdx = 1;
            ap->Desc = DescribeStd("C", scaledExcept(params, sc));
        } else if (name == "R") {
            shape = RectPoly(0, 0, mm(0), mm(1), 0);
            holeIdx = 2;
            ap->Desc = DescribeStd("R", scaledExcept(params, sc));
        } else if (name == "O") {
            shape = ObroundShape(mm(0), mm(1));
            holeIdx = 2;
            ap->Desc = DescribeStd("O", scaledExcept(params, sc));
        } else if (name == "P") {
            int n = params.size() > 1 ? (int)params[1] : 3;
            if (n < 3 || n > 1000) n = std::max(3, std::min(n, 1000));
            double rot = params.size() > 2 ? params[2] : 0.0;
            shape = RegularPoly(0, 0, mm(0), n, rot);
            holeIdx = 3;
            ap->Desc = DescribeStd("P", scaledExcept(params, sc, {1, 2}));
        } else {
            auto it = macros.find(name);
            if (it == macros.end()) {
                warn(su::Format("D%d uses undefined macro \"%s\"", d, name.c_str()));
                shape = std::make_shared<Composite>();
            } else {
                shape = it->second->Instantiate(params, sc, [this](const std::string& w) { warn(w); });
            }
            std::vector<std::string> ps;
            for (double v : params) ps.push_back(su::FmtG(v));
            ap->Desc = "Macro " + name;
            if (!ps.empty()) ap->Desc += " (" + su::Join(ps, ", ") + ")";
        }
        // optional hole
        if (holeIdx >= 0 && (int)params.size() > holeIdx && params[holeIdx] > 0) {
            ShapeP hole;
            if ((int)params.size() > holeIdx + 1 && params[holeIdx + 1] > 0)
                hole = RectPoly(0, 0, mm(holeIdx), mm(holeIdx + 1), 0);
            else
                hole = std::make_shared<Circle>(Pt(), mm(holeIdx) / 2);
            Prim a, h;
            a.shape = shape;
            a.Dark = true;
            h.shape = hole;
            h.Dark = false;
            a.UpdateBox();
            h.UpdateBox();
            auto comp = std::make_shared<Composite>();
            comp->Items = {a, h};
            shape = comp;
            ap->Round = false;
        }
        ap->shape = shape;
        l->Apertures[d] = ap;
    }

    double coord(std::string s) const {
        if (s.empty()) return 0;
        if (su::ContainsChar(s, '.')) return su::Float(s) * scale;
        bool neg = false;
        if (s[0] == '-' || s[0] == '+') {
            neg = s[0] == '-';
            s = s.substr(1);
        }
        if (omitTrailing) {
            size_t tot = intD + decD;
            while (s.size() < tot) s += "0";
        }
        long long v;
        if (!su::ParseInt(s, v)) v = (long long)su::Float(s);
        double r = double(v) / std::pow(10.0, decD) * scale;
        return neg ? -r : r;
    }

    std::shared_ptr<ObjAttr> attr() {
        if (objAttr.empty()) return nullptr;
        if (!curAttr) {
            auto a = std::make_shared<ObjAttr>();
            for (auto& kv : objAttr) {
                const std::string& k = kv.first;
                const std::string& v = kv.second;
                if (k == ".N") a->Net = v;
                else if (k == ".C") a->Comp = v;
                else if (k == ".P") {
                    auto parts = su::SplitN(v, ",", 3);
                    a->Comp = parts[0];
                    if (parts.size() > 1) a->Pin = parts[1];
                    if (parts.size() > 2) a->PinName = parts[2];
                } else {
                    a->Other[k] = v;
                }
            }
            curAttr = a;
        }
        return curAttr;
    }

    void word(const std::string& w) {
        if (su::HasPrefix(w, "G04") || su::HasPrefix(w, "G4 ") || w == "G4") return;
        bool hasX = false, hasY = false, hasI = false, hasJ = false;
        std::string xs, ys, is, js;
        int dcode = -1;
        for (auto& kv : SplitLetters(w)) {
            switch (kv.letter) {
                case 'G': {
                    int g = su::Atoi(kv.val);
                    switch (g) {
                        case 1: interp = 1; break;
                        case 2: interp = 2; break;
                        case 3: interp = 3; break;
                        case 4: return;  // comment
                        case 36:
                            endStroke();
                            region = true;
                            contour.clear();
                            break;
                        case 37:
                            closeContour();
                            region = false;
                            break;
                        case 74: multiQuad = false; quadSet = true; break;
                        case 75: multiQuad = true; quadSet = true; break;
                        case 70:
                            scale = 25.4;
                            unitSet = true;
                            if (l->Units.empty()) l->Units = "inch";
                            break;
                        case 71:
                            scale = 1;
                            unitSet = true;
                            if (l->Units.empty()) l->Units = "mm";
                            break;
                        case 90: incremental = false; break;
                        case 91: incremental = true; break;
                    }
                    break;
                }
                case 'X': hasX = true; xs = kv.val; break;
                case 'Y': hasY = true; ys = kv.val; break;
                case 'I': hasI = true; is = kv.val; break;
                case 'J': hasJ = true; js = kv.val; break;
                case 'D': dcode = su::Atoi(kv.val); break;
                case 'M': {
                    int m = su::Atoi(kv.val);
                    if (m == 2 || m == 0) done = true;
                    break;
                }
            }
        }
        if (dcode >= 10) {
            endStroke();
            auto it = l->Apertures.find(dcode);
            if (it == l->Apertures.end()) {
                warn(su::Format("Undefined aperture D%d selected", dcode));
                cur.reset();
            } else {
                cur = it->second;
            }
            return;
        }
        bool hasXY = hasX || hasY;
        if (dcode < 0) {
            if (!hasXY) return;
            dcode = lastD;
            if (dcode == 0) {  // update position only
                Pt np = newPos(hasX, hasY, xs, ys);
                x = np.X;
                y = np.Y;
                return;
            }
        }
        lastD = dcode;
        Pt np = newPos(hasX, hasY, xs, ys);
        double oi = hasI ? coord(is) : 0, oj = hasJ ? coord(js) : 0;
        switch (dcode) {
            case 1: draw(np.X, np.Y, oi, oj); break;
            case 2:
                endStroke();
                if (region) closeContour();
                break;
            case 3:
                endStroke();
                flash(np.X, np.Y);
                break;
        }
        x = np.X;
        y = np.Y;
    }

    Pt newPos(bool hasX, bool hasY, const std::string& xs, const std::string& ys) const {
        double nx = x, ny = y;
        if (incremental) {
            if (hasX) nx += coord(xs);
            if (hasY) ny += coord(ys);
        } else {
            if (hasX) nx = coord(xs);
            if (hasY) ny = coord(ys);
        }
        return {nx, ny};
    }

    // Returns centre, radius, start angle and signed sweep.
    void computeArc(double x0, double y0, double x1, double y1, double i, double j, bool ccw, Pt& outC, double& outR,
                    double& outA0, double& outSw) const {
        Pt start(x0, y0), end(x1, y1);
        bool multi = multiQuad;
        if (!quadSet && (i < 0 || j < 0)) multi = true;
        auto sweepOf = [&](Pt c, double& a0, double& sw) {
            a0 = std::atan2(y0 - c.Y, x0 - c.X);
            double a1 = std::atan2(y1 - c.Y, x1 - c.X);
            sw = a1 - a0;
            if (ccw) {
                while (sw <= 1e-12) sw += 2 * kPi;
            } else {
                while (sw >= -1e-12) sw -= 2 * kPi;
            }
        };
        if (multi) {
            Pt c(x0 + i, y0 + j);
            double r = (start.Dist(c) + end.Dist(c)) / 2, a0, sw;
            sweepOf(c, a0, sw);
            if (start.Dist(end) < 1e-9) sw = ccw ? 2 * kPi : -2 * kPi;
            else if (std::fabs(sw) > 2 * kPi - 1e-6) sw = 0;
            outC = c; outR = r; outA0 = a0; outSw = sw;
            return;
        }
        // single quadrant: try the four sign combinations
        i = std::fabs(i);
        j = std::fabs(j);
        double best = -1, ba = 0, bs = 0, br = 0;
        Pt bc;
        for (double sx : {1.0, -1.0})
            for (double sy : {1.0, -1.0}) {
                Pt c(x0 + sx * i, y0 + sy * j);
                double a0, sw;
                sweepOf(c, a0, sw);
                if (std::fabs(sw) > kPi / 2 + 1e-3) continue;
                double err = std::fabs(start.Dist(c) - end.Dist(c));
                if (best < 0 || err < best) {
                    best = err; bc = c; ba = a0; bs = sw;
                    br = (start.Dist(c) + end.Dist(c)) / 2;
                }
            }
        if (best < 0) {
            Pt c(x0 + i, y0 + j);
            double a0, sw;
            sweepOf(c, a0, sw);
            outC = c; outR = start.Dist(c); outA0 = a0; outSw = sw;
            return;
        }
        outC = bc; outR = br; outA0 = ba; outSw = bs;
    }

    void draw(double nx, double ny, double i, double j) {
        Seg seg;
        seg.P0 = {x, y};
        seg.P1 = {nx, ny};
        if (interp != 1) {
            Pt c;
            double r, a0, sw;
            computeArc(x, y, nx, ny, i, j, interp == 3, c, r, a0, sw);
            if (sw != 0) {
                seg.Arc = true;
                seg.C = c;
                seg.R = r;
                seg.A0 = a0;
                seg.Sweep = sw;
            }
        }
        if (region) {
            if (contour.empty()) contour.push_back({x, y});
            if (seg.Arc) {
                auto pts = ArcPoints(seg.C, seg.R, seg.A0, seg.Sweep, 0.0002);
                contour.insert(contour.end(), pts.begin() + 1, pts.end() - 1);
            }
            contour.push_back({nx, ny});
            return;
        }
        auto ap = cur;
        if (!ap) {
            warn("Draw (D01) without a selected aperture");
            return;
        }
        ap->Uses++;
        auto at = attr();
        if (strokeIdx >= 0) {
            Prim& s = prims[strokeIdx];
            if (s.D == ap->D && s.Dark == dark && s.Attr == at) {
                if (s.shape->Type() == ShapeType::Stroke) {
                    auto sh = static_cast<Stroke*>(s.shape.get());
                    if (sh->Segs.back().P1.Dist(seg.P0) < 1e-9) {
                        sh->Segs.push_back(seg);
                        return;
                    }
                } else if (s.shape->Type() == ShapeType::Sweep) {
                    auto sh = static_cast<Sweep*>(s.shape.get());
                    if (sh->Segs.back().P1.Dist(seg.P0) < 1e-9) {
                        sh->Segs.push_back(seg);
                        return;
                    }
                }
            }
        }
        ShapeP shape;
        if (ap->Round) {
            auto st = std::make_shared<Stroke>();
            st->Segs.push_back(seg);
            st->W = ap->Dia * ls;
            shape = st;
        } else {
            auto sw = std::make_shared<Sweep>();
            sw->Segs.push_back(seg);
            sw->Ap = OutlinePoints(loadXf(*ap));
            shape = sw;
        }
        Prim pr;
        pr.shape = shape;
        pr.Dark = dark;
        pr.kind = Kind::Track;
        pr.D = ap->D;
        pr.Attr = at;
        prims.push_back(std::move(pr));
        strokeIdx = (long)prims.size() - 1;
    }

    void endStroke() { strokeIdx = -1; }

    void closeContour() {
        if (contour.size() >= 3) {
            std::vector<Pt> pts = contour;
            if (pts.front().Dist(pts.back()) < 1e-9) pts.pop_back();
            if (pts.size() >= 3) {
                Prim pr;
                pr.shape = std::make_shared<Polygon>(std::move(pts));
                pr.Dark = dark;
                pr.kind = Kind::Region;
                pr.Attr = attr();
                prims.push_back(std::move(pr));
            }
        }
        contour.clear();
    }

    // The aperture shape with the LM/LR/LS transforms applied.
    ShapeP loadXf(const Aperture& ap) {
        if (!lmX && !lmY && lr == 0 && ls == 1) return ap.shape;
        std::string key = su::Format("%d/%d/%d/%.17g/%.17g", ap.D, (int)lmX, (int)lmY, lr, ls);
        auto it = xfCache.find(key);
        if (it != xfCache.end()) return it->second;
        Affine m = ScaleAffine(lmX ? -1 : 1, lmY ? -1 : 1);
        m = RotateAffine(lr).Mul(m);
        m = ScaleAffine(ls, ls).Mul(m);
        ShapeP s = TransformShape(ap.shape, m);
        xfCache[key] = s;
        return s;
    }

    void flash(double fx, double fy) {
        if (region) {
            warn("Flash (D03) inside a region was ignored");
            return;
        }
        auto ap = cur;
        if (!ap) {
            warn("Flash (D03) without a selected aperture");
            return;
        }
        ap->Uses++;
        Prim pr;
        pr.shape = loadXf(*ap);
        pr.Off = {fx, fy};
        pr.Dark = dark;
        pr.kind = Kind::Flash;
        pr.D = ap->D;
        pr.Attr = attr();
        prims.push_back(std::move(pr));
    }

    void endSR() {
        if (!srOn) return;
        srOn = false;
        size_t n = prims.size() - srStart;
        if ((double)n * srX * srY > 5000000) {
            warn("Step & repeat would create too many objects - only the first copy is shown");
            return;
        }
        std::vector<Prim> copies;
        copies.reserve(n * (srX * srY - 1));
        for (int iy = 0; iy < srY; iy++)
            for (int ix = 0; ix < srX; ix++) {
                if (ix == 0 && iy == 0) continue;
                Pt d(ix * srI, iy * srJ);
                for (size_t k = srStart; k < srStart + n; k++) {
                    Prim c = prims[k];
                    c.Off = prims[k].Off + d;
                    copies.push_back(std::move(c));
                }
            }
        prims.insert(prims.end(), copies.begin(), copies.end());
    }

    void applyImageTransform() {
        Affine m;
        if (swapAB) {
            m.A = 0; m.B = 1; m.C = 1; m.D = 0;
        }
        if (ofA != 0 || ofB != 0) m = TranslateAffine(ofA * scale, ofB * scale).Mul(m);
        if (sfA != 1 || sfB != 1) m = ScaleAffine(sfA, sfB).Mul(m);
        if (mirA || mirB) m = ScaleAffine(mirA ? -1 : 1, mirB ? -1 : 1).Mul(m);
        if (ir != 0) m = RotateAffine(ir).Mul(m);
        if (m.IsIdentity()) return;
        Affine lin = m;
        lin.E = lin.F = 0;
        std::map<const Shape*, ShapeP> cache;
        for (auto& pr : l->Prims) {
            auto it = cache.find(pr.shape.get());
            ShapeP ns;
            if (it == cache.end()) {
                ns = TransformShape(pr.shape, lin);
                cache[pr.shape.get()] = ns;
            } else {
                ns = it->second;
            }
            pr.shape = ns;
            pr.Off = m.Apply(pr.Off);
        }
    }
};

}  // namespace

LayerP ParseGerber(const std::string& data, const std::string& name) {
    auto l = std::make_shared<Layer>();
    l->Name = name;
    GParser p(l.get());
    p.run(data);
    p.endStroke();
    if (p.region) p.closeContour();
    p.endSR();
    l->Prims = std::move(p.prims);
    if (!p.unitSet) {
        l->Warn("No unit (MO) command found - assuming inch");
        l->Units = "inch (assumed)";
    }
    if (!p.fsSet) l->Warn("No format (FS) command found - assuming 2.4 leading-zero omitted");
    l->Format = su::Format("%d.%d, %s omitted, %s", p.intD, p.decD, p.omitTrailing ? "trailing zeros" : "leading zeros",
                           p.incremental ? "incremental" : "absolute");
    p.applyImageTransform();
    l->Finish();
    return l;
}

}  // namespace gerber
