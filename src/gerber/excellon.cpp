// Excellon (NC drill) parser, with Allegro/KiCad header heuristics.
#include <cmath>
#include <regex>

#include "../util/strutil.h"
#include "layer.h"

namespace gerber {

std::shared_ptr<NCParam> ParseNCParam(const std::string& data) {
    auto n = std::make_shared<NCParam>();
    std::string lead, trail;
    for (auto& line : su::Split(su::ReplaceAll(data, "\r", "\n"), "\n")) {
        auto f = su::Fields(su::ToUpper(line));
        if (f.size() < 2) continue;
        if (f[0] == "FORMAT") {
            auto parts = su::Split(f[1], ".");
            if (parts.size() == 2) {
                bool o1, o2;
                int a = su::Atoi(parts[0], &o1), b = su::Atoi(parts[1], &o2);
                if (o1 && o2) {
                    n->HasFormat = true;
                    n->Int = a;
                    n->Dec = b;
                }
            }
        } else if (f[0] == "OUTPUT_UNITS") {
            n->HasUnits = true;
            n->Metric = su::HasPrefix(f[1], "METRIC") || su::HasPrefix(f[1], "MM");
        } else if (f[0] == "SUPPRESS_LEAD_ZEROES" || f[0] == "SUPPRESS_LEAD_ZEROS") {
            lead = f[1];
        } else if (f[0] == "SUPPRESS_TRAIL_ZEROES" || f[0] == "SUPPRESS_TRAIL_ZEROS") {
            trail = f[1];
        }
    }
    if (lead == "YES") {
        n->HasZeros = true;
        n->Zeros = 'L';
    } else if (trail == "YES") {
        n->HasZeros = true;
        n->Zeros = 'T';
    }
    if (!n->HasFormat && !n->HasUnits && !n->HasZeros) return nullptr;
    return n;
}

namespace {

const std::regex& reAllegroTool() {
    static const std::regex r(R"(^;?\s*T(\d+)\s+Holesize\s*[\d.]*\s*=\s*([\d.]+)(.*)$)", std::regex::icase);
    return r;
}
const std::regex& reFileFormat() {
    static const std::regex r(R"(FILE_FORMAT\s*=\s*(\d)\s*:\s*(\d))", std::regex::icase);
    return r;
}
const std::regex& reKicadFormat() {
    static const std::regex r(R"(FORMAT\s*=\s*\{\s*([\d-])\s*:\s*([\d-])\s*/\s*(\w+)\s*/\s*(\w+)\s*/\s*([^}]*)\})",
                              std::regex::icase);
    return r;
}

std::vector<std::string> splitLines(const std::string& data) {
    std::string s = su::ReplaceAll(su::Trim(data, std::string(1, '\0')), "\r", "\n");
    std::vector<std::string> out;
    for (auto& r : su::Split(s, "\n")) {
        std::string t = su::TrimSpace(r);
        if (!t.empty()) out.push_back(t);
    }
    return out;
}

char guessZeros(const std::vector<std::string>& samples, const DrillFormat& f) {
    if (samples.empty()) return f.Zeros;
    bool sameLen = true;
    int endZero = 0;
    for (auto& s : samples) {
        if (s.size() != samples[0].size()) sameLen = false;
        if (su::HasSuffix(s, "0")) endZero++;
    }
    if (sameLen && (int)samples[0].size() == f.Int + f.Dec) return 'L';  // either interpretation works
    if (samples.size() >= 8 && double(endZero) / samples.size() < 0.03) return 'T';
    return 'L';
}

// "T01C0.035" -> 1, "C0.035"
int toolNumber(const std::string& s, std::string& rest) {
    size_t j = 1;
    while (j < s.size() && su::IsDigit(s[j])) j++;
    rest = s.substr(j);
    return su::Atoi(s.substr(1, j - 1));
}

bool toolDiaParam(const std::string& rest, double& v) {
    size_t k = rest.find('C');
    if (k == std::string::npos) return false;
    size_t j = k + 1;
    while (j < rest.size() && (su::IsDigit(rest[j]) || rest[j] == '.')) j++;
    return su::ParseFloat(rest.substr(k + 1, j - k - 1), v);
}

class DParser {
public:
    LayerP l;
    DrillFormat fmt;
    // what the file itself says
    bool hdrUnits = false, hdrZeros = false, hdrDigits = false;
    DrillFormat fileFmt;

    bool probe = false;
    std::vector<std::string> samples;

    std::map<int, std::shared_ptr<Circle>> shapes;  // one shared shape per tool
    int cur = 0;
    double x = 0, y = 0;
    bool incr = false;
    bool header = false;
    std::string plated;
    bool route = false;
    bool sawXY = false;
    Pt zero;
    bool down = false;
    bool sawM15 = false;
    int gmode = 0;
    long strokeIdx = -1;
    double unitScale = 25.4;

    void init(const std::string& name, const DrillFormat& f) {
        l = std::make_shared<Layer>();
        l->Name = name;
        l->IsDrill = true;
        fmt = f;
        unitScale = f.Metric ? 1 : 25.4;
    }

    DrillTool& tool(int t) {
        auto it = l->Tools.find(t);
        if (it == l->Tools.end()) {
            auto tl = std::make_shared<DrillTool>();
            tl->T = t;
            tl->Plated = plated;
            l->Tools[t] = tl;
            shapes[t] = std::make_shared<Circle>(Pt(), 0.15);
            return *tl;
        }
        return *it->second;
    }

    void setDia(int t, double dia) {
        DrillTool& tl = tool(t);
        tl.Dia = dia;
        shapes[t]->R = dia / 2;
        if (!plated.empty()) tl.Plated = plated;
    }

    double num(std::string s) {
        if (s.empty()) return 0;
        if (su::ContainsChar(s, '.')) return su::Float(s) * unitScale;
        bool neg = false;
        if (s[0] == '-' || s[0] == '+') {
            neg = s[0] == '-';
            s = s.substr(1);
        }
        if (probe) samples.push_back(s);
        if (fmt.Zeros == 'T')
            while ((int)s.size() < fmt.Int + fmt.Dec) s += "0";
        long long v;
        su::ParseInt(s, v);
        double r = double(v) / std::pow(10.0, fmt.Dec) * unitScale;
        return neg ? -r : r;
    }

    void comment(const std::string& c) {
        std::string u = su::ToUpper(c);
        std::smatch m;
        if (std::regex_search(c, m, reAllegroTool())) {
            int t = su::Atoi(m[1].str());
            double v = su::Float(m[2].str());
            std::string tail = su::ToUpper(m[3].str());
            if (su::Contains(tail, "MILS") || su::Contains(tail, " MIL")) v *= 0.0254;
            else if (su::Contains(tail, "INCH")) v *= 25.4;
            else if (su::Contains(tail, "MM") || su::Contains(tail, "METRIC")) {
            } else v *= 0.0254;  // Allegro default is mils
            auto it = l->Tools.find(t);
            if (it == l->Tools.end() || it->second->Dia == 0) setDia(t, v);
            if (su::Contains(tail, "NON_PLATED") || su::Contains(tail, "NON-PLATED")) l->Tools[t]->Plated = "NPTH";
            else if (su::Contains(tail, "PLATED")) l->Tools[t]->Plated = "PTH";
            return;
        }
        if (std::regex_search(c, m, reFileFormat())) {
            fileFmt.Int = su::Atoi(m[1].str());
            fileFmt.Dec = su::Atoi(m[2].str());
            hdrDigits = true;
            return;
        }
        if (std::regex_search(c, m, reKicadFormat())) {
            if (m[1].str() != "-") {
                fileFmt.Int = su::Atoi(m[1].str());
                fileFmt.Dec = su::Atoi(m[2].str());
                hdrDigits = true;
            }
            std::string zs = su::ToLower(m[5].str());
            if (su::Contains(zs, "suppress trailing")) {
                fileFmt.Zeros = 'T';
                hdrZeros = true;
            } else if (su::Contains(zs, "suppress leading")) {
                fileFmt.Zeros = 'L';
                hdrZeros = true;
            }
            return;
        }
        if (su::Contains(u, "TYPE=NON_PLATED") || su::Contains(u, "NONPLATED") || su::Contains(u, "NON_PLATED"))
            plated = "NPTH";
        else if (su::Contains(u, "TYPE=PLATED") || su::Contains(u, ",PLATED,") || su::Contains(u, "PLATED,PTH"))
            plated = "PTH";
        size_t k = c.find("TF.FileFunction");
        if (k != std::string::npos) {
            std::string v = su::TrimSpace(c.substr(k + 15));
            v = su::TrimPrefix(v, ",");
            v = su::TrimSuffix(v, "*");
            l->FileFunction = v;
            l->FileAttrs[".FileFunction"] = v;
        }
        k = c.find("TF.GenerationSoftware");
        if (k != std::string::npos) l->Generator = su::TrimPrefix(su::TrimSpace(c.substr(k + 21)), ",");
    }

    void run(const std::vector<std::string>& lines) {
        for (std::string ln : lines) {
            if (ln[0] == ';') {
                comment(ln.substr(1));
                continue;
            }
            size_t ci = ln.find(';');
            if (ci != std::string::npos && ci > 0) {
                comment(ln.substr(ci + 1));
                ln = su::TrimSpace(ln.substr(0, ci));
            }
            std::string up = su::ToUpper(ln);
            if (up.empty()) continue;
            if (up == "M48") {
                header = true;
                continue;
            }
            if (up == "%" || up == "M95") {
                header = false;
                continue;
            }
            if (su::HasPrefix(up, "METRIC") || su::HasPrefix(up, "INCH")) {
                hdrUnits = true;
                fileFmt.Metric = su::HasPrefix(up, "METRIC");
                auto parts = su::Split(up, ",");
                for (size_t i = 1; i < parts.size(); i++) {
                    std::string part = su::TrimSpace(parts[i]);
                    if (part == "LZ") {
                        fileFmt.Zeros = 'T';
                        hdrZeros = true;
                    } else if (part == "TZ") {
                        fileFmt.Zeros = 'L';
                        hdrZeros = true;
                    } else if (su::ContainsChar(part, '.')) {
                        auto d = su::Split(part, ".");
                        fileFmt.Int = (int)d[0].size();
                        fileFmt.Dec = (int)d[1].size();
                        hdrDigits = true;
                    }
                }
                continue;
            }
            if (su::HasPrefix(up, "FMAT") || su::HasPrefix(up, "VER") || su::HasPrefix(up, "DETECT") ||
                su::HasPrefix(up, "ATC") || su::HasPrefix(up, "BLKD") || su::HasPrefix(up, "SBK") ||
                su::HasPrefix(up, "TCST") || su::HasPrefix(up, "OM48") || su::HasPrefix(up, "AFS"))
                continue;
            if (su::HasPrefix(up, "ICI")) {
                incr = su::Contains(up, "ON");
                continue;
            }
            if (up == "M71" || up == "M72") {
                bool metric = up == "M71";
                if (!hdrUnits && !sawXY) {  // units given only in the body, before any coordinate
                    hdrUnits = true;
                    fileFmt.Metric = metric;
                }
                unitScale = metric ? 1 : 25.4;
                continue;
            }
            if (up == "M30" || up == "M00" || up == "M02") {
                endStroke();
                continue;
            }
            if (header) {
                // a header without a "%" terminator ends at the first body command
                char c = up[0];
                if (c == 'X' || c == 'Y' || c == 'G' || (c == 'R' && up.size() > 1 && su::IsDigit(up[1])) ||
                    (c == 'T' && up.size() > 1 && su::IsDigit(up[1]) && !su::ContainsChar(up, 'C')))
                    header = false;
            }
            if (up[0] == 'T' && up.size() > 1 && su::IsDigit(up[1])) {
                std::string rest;
                int t = toolNumber(up, rest);
                double d;
                if (toolDiaParam(rest, d)) {
                    setDia(t, d * unitScale);
                    if (header) continue;
                }
                if (!header) {
                    endStroke();
                    cur = t;
                    if (t != 0) tool(t);
                }
                continue;
            }
            if (header) continue;
            body(up);
        }
    }

    void coords(const std::string& s, double& ox, double& oy, bool& hasX, bool& hasY) {
        ox = x;
        oy = y;
        hasX = hasY = false;
        for (auto& kv : SplitLetters(s)) {
            if (kv.letter == 'X') {
                hasX = true;
                double v = num(kv.val);
                ox = incr ? x + v : v;
            } else if (kv.letter == 'Y') {
                hasY = true;
                double v = num(kv.val);
                oy = incr ? y + v : v;
            }
        }
        if (hasX || hasY) sawXY = true;
    }
    Pt coordsPt(const std::string& s) {
        double cx, cy;
        bool hx, hy;
        coords(s, cx, cy, hx, hy);
        return {cx, cy};
    }

    double dia() {
        DrillTool& t = tool(cur);
        return t.Dia <= 0 ? 0.3 : t.Dia;
    }

    void hit(double hx, double hy) {
        if (probe || cur == 0) return;
        tool(cur).Hits++;
        Prim p;
        p.shape = shapes[cur];
        p.Off = Pt(hx, hy) + zero;
        p.Dark = true;
        p.kind = Kind::Drill;
        p.D = cur;
        l->Prims.push_back(std::move(p));
    }

    void slot(Pt a, Pt b) {
        if (probe || cur == 0) return;
        tool(cur).Slots++;
        auto st = std::make_shared<Stroke>();
        st->W = dia();
        Seg sg;
        sg.P0 = a;
        sg.P1 = b;
        st->Segs.push_back(sg);
        Prim p;
        p.shape = st;
        p.Off = zero;
        p.kind = Kind::Slot;
        p.D = cur;
        l->Prims.push_back(std::move(p));
    }

    void routeSeg(const Seg& s) {
        if (probe || cur == 0) return;
        if (strokeIdx >= 0) {
            auto st = static_cast<Stroke*>(l->Prims[strokeIdx].shape.get());
            if (st->Segs.back().P1.Dist(s.P0) < 1e-9) {
                st->Segs.push_back(s);
                return;
            }
        }
        tool(cur).Slots++;
        auto st = std::make_shared<Stroke>();
        st->W = dia();
        st->Segs.push_back(s);
        Prim p;
        p.shape = st;
        p.Off = zero;
        p.kind = Kind::Slot;
        p.D = cur;
        l->Prims.push_back(std::move(p));
        strokeIdx = (long)l->Prims.size() - 1;
    }

    void endStroke() { strokeIdx = -1; }

    void body(const std::string& up) {
        // slot: X..Y..G85X..Y..
        size_t k = up.find("G85");
        if (k != std::string::npos) {
            Pt p0 = coordsPt(up.substr(0, k));
            x = p0.X;
            y = p0.Y;
            Pt p1 = coordsPt(up.substr(k + 3));
            slot(p0, p1);
            x = p1.X;
            y = p1.Y;
            return;
        }
        // repeat: R<n>X..Y..
        if (up[0] == 'R' && up.size() > 1 && su::IsDigit(up[1])) {
            size_t j = 1;
            while (j < up.size() && su::IsDigit(up[j])) j++;
            int n = su::Atoi(up.substr(1, j - 1));
            if (n > 100000) {
                l->Warn("Implausible repeat count ignored");
                n = 0;
            }
            bool saveIncr = incr;
            incr = true;
            double ox = x, oy = y;
            x = y = 0;
            Pt d = coordsPt(up.substr(j));
            x = ox;
            y = oy;
            incr = saveIncr;
            for (int i = 0; i < n; i++) {
                x += d.X;
                y += d.Y;
                hit(x, y);
            }
            return;
        }
        int g = -1, m = -1;
        for (auto& kv : SplitLetters(up)) {
            if (kv.letter == 'G' && g < 0) g = su::Atoi(kv.val);
            if (kv.letter == 'M') m = su::Atoi(kv.val);
        }
        switch (m) {
            case 15:
                down = true;
                sawM15 = true;
                return;
            case 16:
            case 17:
                down = false;
                endStroke();
                return;
        }
        switch (g) {
            case 93: {
                zero = coordsPt(up);
                x = y = 0;
                return;
            }
            case 90: incr = false; return;
            case 91: incr = true; return;
            case 5:
                route = false;
                down = false;
                endStroke();
                return;
            case 0: {
                route = true;
                gmode = 0;
                down = false;
                endStroke();
                Pt p = coordsPt(up);
                x = p.X;
                y = p.Y;
                return;
            }
            case 1:
            case 2:
            case 3:
                route = true;
                gmode = g;
                break;
        }
        double nx, ny;
        bool hasX, hasY;
        coords(up, nx, ny, hasX, hasY);
        if (!hasX && !hasY) return;
        if (route) {
            bool dn = down || !sawM15;
            if (gmode == 0 || !dn) {
                endStroke();
                x = nx;
                y = ny;
                return;
            }
            Pt a(x, y), b(nx, ny);
            if (gmode == 1) {
                Seg s;
                s.P0 = a;
                s.P1 = b;
                routeSeg(s);
            } else {
                routeSeg(arcSeg(up, a, b, gmode == 3));
            }
            x = nx;
            y = ny;
            return;
        }
        x = nx;
        y = ny;
        hit(nx, ny);
    }

    Seg arcSeg(const std::string& up, Pt a, Pt b, bool ccw) {
        Pt c;
        bool found = false, hasI = false, hasJ = false;
        double iv = 0, jv = 0;
        Seg line;
        line.P0 = a;
        line.P1 = b;
        for (auto& kv : SplitLetters(up)) {
            if (kv.letter == 'A') {
                double r = num(kv.val);
                // centre from radius: pick the minor arc
                Pt mid((a.X + b.X) / 2, (a.Y + b.Y) / 2);
                double d = a.Dist(b);
                if (d == 0 || r < d / 2) return line;
                double h = std::sqrt(r * r - d * d / 4);
                Pt u(-(b.Y - a.Y) / d, (b.X - a.X) / d);
                c = ccw ? mid + u * h : mid - u * h;
                found = true;
            } else if (kv.letter == 'I') {
                iv = num(kv.val);
                hasI = true;
            } else if (kv.letter == 'J') {
                jv = num(kv.val);
                hasJ = true;
            }
        }
        if (!found && (hasI || hasJ)) {
            c = {a.X + iv, a.Y + jv};
            found = true;
        }
        if (!found) return line;
        double a0 = std::atan2(a.Y - c.Y, a.X - c.X), a1 = std::atan2(b.Y - c.Y, b.X - c.X);
        double sw = a1 - a0;
        if (ccw) {
            while (sw <= 0) sw += 2 * kPi;
        } else {
            while (sw >= 0) sw -= 2 * kPi;
        }
        Seg s;
        s.Arc = true;
        s.P0 = a;
        s.P1 = b;
        s.C = c;
        s.R = a.Dist(c);
        s.A0 = a0;
        s.Sweep = sw;
        return s;
    }
};

}  // namespace

LayerP ParseExcellon(const std::string& data, const std::string& name, const DrillOptions& opt) {
    auto lines = splitLines(data);

    // pass 1: learn what the file declares and sample coordinates
    DParser probe;
    probe.probe = true;
    probe.init(name, DrillFormat{});
    probe.run(lines);

    DrillFormat f;
    std::vector<std::string> src;
    if (probe.hdrUnits) f.Metric = probe.fileFmt.Metric;
    else if (opt.NC && opt.NC->HasUnits) f.Metric = opt.NC->Metric;
    if (f.Metric) {
        f.Int = 3;
        f.Dec = 3;
    }
    if (probe.hdrDigits) {
        f.Int = probe.fileFmt.Int;
        f.Dec = probe.fileFmt.Dec;
        src.push_back("digits from file");
    } else if (opt.NC && opt.NC->HasFormat) {
        f.Int = opt.NC->Int;
        f.Dec = opt.NC->Dec;
        src.push_back("digits from nc_param.txt");
    }
    bool zerosKnown = false;
    if (probe.hdrZeros) {
        f.Zeros = probe.fileFmt.Zeros;
        zerosKnown = true;
        src.push_back("zeros from file");
    } else if (opt.NC && opt.NC->HasZeros) {
        f.Zeros = opt.NC->Zeros;
        zerosKnown = true;
        src.push_back("zeros from nc_param.txt");
    }
    if (!zerosKnown) {
        f.Zeros = guessZeros(probe.samples, f);
        if (!probe.samples.empty()) src.push_back("zeros auto-detected");
        if (f.Zeros == 'T') {
            int maxLen = 0;
            for (auto& s : probe.samples) maxLen = std::max(maxLen, (int)s.size());
            if (!probe.hdrDigits && maxLen > f.Int + f.Dec) f.Int = maxLen - f.Dec;
        }
    }
    if (opt.Override) {
        f = *opt.Override;
        src = {"user override"};
    }

    DParser p;
    p.init(name, f);
    p.run(lines);
    p.endStroke();
    LayerP l = p.l;
    l->DrillFmt = f;
    l->DrillFmtSource = su::Join(src, ", ");
    if (l->DrillFmtSource.empty()) l->DrillFmtSource = "defaults";
    l->Units = f.Metric ? "mm" : "inch";
    l->Format = f.String();
    for (auto& kv : l->Tools)
        if (kv.second->Dia <= 0 && (kv.second->Hits > 0 || kv.second->Slots > 0))
            l->Warn(su::Format("Tool T%d has no diameter - drawn as 0.30 mm", kv.first));
    if (su::Contains(su::ToUpper(name), "NPTH") || su::Contains(su::ToUpper(l->FileFunction), "NONPLATED"))
        for (auto& kv : l->Tools)
            if (kv.second->Plated.empty()) kv.second->Plated = "NPTH";
    l->Finish();
    return l;
}

}  // namespace gerber
