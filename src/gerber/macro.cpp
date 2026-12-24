// Aperture macros (AM): expression evaluation and primitive instantiation.
#include "macro.h"

#include <algorithm>
#include <stdexcept>

#include "../util/strutil.h"

namespace gerber {

std::shared_ptr<MacroDef> ParseMacro(const std::string& block) {
    // block = "AMname*stmt*stmt*..."
    auto parts = su::Split(block.substr(2), "*");
    auto m = std::make_shared<MacroDef>();
    m->name = su::TrimSpace(parts[0]);
    for (size_t i = 1; i < parts.size(); i++) {
        std::string s = su::TrimSpace(parts[i]);
        if (!s.empty()) m->stmts.push_back(s);
    }
    return m;
}

namespace {

struct ExprError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Recursive-descent evaluator for macro arithmetic: + - x X / ( ) $n.
struct ExprParser {
    std::string s;
    size_t i = 0;
    const std::map<int, double>& vars;
    ExprParser(std::string str, const std::map<int, double>& v) : s(std::move(str)), vars(v) {}

    double sum() {
        double v = term();
        while (i < s.size()) {
            char c = s[i];
            if (c != '+' && c != '-') break;
            i++;
            double r = term();
            v = c == '+' ? v + r : v - r;
        }
        return v;
    }
    double term() {
        double v = factor();
        while (i < s.size()) {
            char c = s[i];
            if (c != 'x' && c != 'X' && c != '/') break;
            i++;
            double r = factor();
            if (c == '/') v = r == 0 ? 0 : v / r;
            else v *= r;
        }
        return v;
    }
    double factor() {
        if (i >= s.size()) throw ExprError("unexpected end of expression");
        char c = s[i];
        if (c == '+') {
            i++;
            return factor();
        }
        if (c == '-') {
            i++;
            return -factor();
        }
        if (c == '(') {
            i++;
            double v = sum();
            if (i < s.size() && s[i] == ')') i++;
            return v;
        }
        if (c == '$') {
            i++;
            size_t j = i;
            while (i < s.size() && su::IsDigit(s[i])) i++;
            int n = su::Atoi(s.substr(j, i - j));
            auto it = vars.find(n);
            return it == vars.end() ? 0 : it->second;
        }
        size_t j = i;
        while (i < s.size() && (su::IsDigit(s[i]) || s[i] == '.')) i++;
        if (j == i) throw ExprError(su::Format("bad character '%c'", c));
        double v;
        if (!su::ParseFloat(s.substr(j, i - j), v)) throw ExprError("bad number " + s.substr(j, i - j));
        return v;
    }
};

}  // namespace

// Evaluates a macro expression. Returns false (and sets err) on a syntax error.
bool EvalExpr(const std::string& src, const std::map<int, double>& vars, double& out, std::string& err) {
    ExprParser p(su::ReplaceAll(src, " ", ""), vars);
    out = 0;
    if (p.s.empty()) return true;
    try {
        out = p.sum();
    } catch (const ExprError& e) {
        out = 0;
        err = e.what();
        return false;
    }
    if (p.i != p.s.size()) {
        err = "unexpected \"" + p.s.substr(p.i) + "\" in expression \"" + src + "\"";
        return false;
    }
    return true;
}

static ShapeP simplifyComposite(std::vector<Prim>& items) {
    if (items.size() == 1 && items[0].Dark && items[0].Off == Pt()) return items[0].shape;
    auto c = std::make_shared<Composite>();
    c->Items = std::move(items);
    return c;
}

// Evaluates the macro with the given parameters; scale converts file units to mm.
ShapeP MacroDef::Instantiate(const std::vector<double>& params, double scale,
                             const std::function<void(const std::string&)>& warn) const {
    std::map<int, double> vars;
    for (size_t i = 0; i < params.size(); i++) vars[(int)i + 1] = params[i];
    std::vector<Prim> items;
    auto add = [&](ShapeP s, bool dark) {
        Prim p;
        p.shape = std::move(s);
        p.Dark = dark;
        p.UpdateBox();
        items.push_back(std::move(p));
    };
    for (auto& st : stmts) {
        if (st[0] == '0' && (st.size() == 1 || st[1] == ' ' || st[1] == ',' || !su::IsDigit(st[1])))
            continue;  // comment
        if (st[0] == '$') {
            size_t eq = st.find('=');
            if (eq != std::string::npos && eq > 0) {
                bool ok;
                int n = su::Atoi(su::TrimSpace(st.substr(1, eq - 1)), &ok);
                if (ok) {
                    double v;
                    std::string err;
                    if (!EvalExpr(st.substr(eq + 1), vars, v, err)) warn("macro " + name + ": " + err);
                    vars[n] = v;
                }
                continue;
            }
        }
        auto fields = su::Split(st, ",");
        double code;
        std::string err;
        if (!EvalExpr(fields[0], vars, code, err)) {
            warn("macro " + name + ": " + err);
            continue;
        }
        std::vector<double> a(fields.size() - 1);
        for (size_t i = 1; i < fields.size(); i++) {
            std::string e2;
            if (!EvalExpr(fields[i], vars, a[i - 1], e2)) warn("macro " + name + ": " + e2);
        }
        auto arg = [&](size_t i) { return i < a.size() ? a[i] : 0.0; };
        bool dark = arg(0) != 0;
        switch ((int)code) {
            case 1: {  // circle: exp, dia, cx, cy, [rot]
                Pt c = Pt(arg(2) * scale, arg(3) * scale).Rot(arg(4));
                add(std::make_shared<Circle>(c, arg(1) * scale / 2), dark);
                break;
            }
            case 2:
            case 20: {  // vector line: exp, width, x1, y1, x2, y2, rot
                double w = arg(1) * scale;
                Pt p1(arg(2) * scale, arg(3) * scale), p2(arg(4) * scale, arg(5) * scale);
                Pt d = p2 - p1;
                double l = d.Len();
                if (l == 0) break;
                Pt n(-d.Y / l * w / 2, d.X / l * w / 2);
                std::vector<Pt> pts = {p1 + n, p2 + n, p2 - n, p1 - n};
                for (auto& p : pts) p = p.Rot(arg(6));
                add(std::make_shared<Polygon>(std::move(pts)), dark);
                break;
            }
            case 21:  // center line: exp, w, h, cx, cy, rot
                add(RectPoly(arg(3) * scale, arg(4) * scale, arg(1) * scale, arg(2) * scale, arg(5)), dark);
                break;
            case 22: {  // lower-left line: exp, w, h, x, y, rot
                double w = arg(1) * scale, h = arg(2) * scale;
                add(RectPoly(arg(3) * scale + w / 2, arg(4) * scale + h / 2, w, h, arg(5)), dark);
                break;
            }
            case 4: {  // outline: exp, n, x0, y0, ..., rot
                int n = (int)arg(1);
                if (n < 1 || (int)a.size() < 2 + 2 * (n + 1)) {
                    warn("macro " + name + ": bad outline primitive");
                    break;
                }
                double rot = (int)a.size() > 2 + 2 * (n + 1) ? a[2 + 2 * (n + 1)] : 0.0;
                std::vector<Pt> pts;
                for (int i = 0; i <= n; i++) pts.push_back(Pt(a[2 + 2 * i] * scale, a[3 + 2 * i] * scale).Rot(rot));
                if (pts.size() > 1 && pts.front() == pts.back()) pts.pop_back();
                add(std::make_shared<Polygon>(std::move(pts)), dark);
                break;
            }
            case 5: {  // polygon: exp, n, cx, cy, dia, rot (rotation about the macro origin)
                auto poly = RegularPoly(arg(2) * scale, arg(3) * scale, arg(4) * scale, std::min((int)arg(1), 1000), 0);
                for (auto& p : poly->Pts) p = p.Rot(arg(5));
                add(poly, dark);
                break;
            }
            case 6: {  // moire: cx, cy, outer dia, thickness, gap, max rings, ch thick, ch len, rot
                Pt c(arg(0) * scale, arg(1) * scale);
                double rot = arg(8);
                double od = arg(2) * scale, th = arg(3) * scale, gap = arg(4) * scale;
                int maxR = std::min((int)arg(5), 200);
                auto comp = std::make_shared<Composite>();
                auto addSub = [&](ShapeP s, bool d) {
                    Prim p;
                    p.shape = std::move(s);
                    p.Dark = d;
                    p.UpdateBox();
                    comp->Items.push_back(std::move(p));
                };
                double d = od;
                for (int i = 0; i < maxR && d > 0; i++) {
                    addSub(std::make_shared<Circle>(c.Rot(rot), d / 2), true);
                    if (d / 2 - th > 0) addSub(std::make_shared<Circle>(c.Rot(rot), d / 2 - th), false);
                    d -= 2 * (th + gap);
                }
                double cht = arg(6) * scale, chl = arg(7) * scale;
                addSub(RectPoly(c.X, c.Y, chl, cht, rot), true);
                addSub(RectPoly(c.X, c.Y, cht, chl, rot), true);
                add(comp, true);
                break;
            }
            case 7: {  // thermal: cx, cy, outer dia, inner dia, gap, rot
                Pt c(arg(0) * scale, arg(1) * scale);
                double rot = arg(5);
                double od = arg(2) * scale, id = arg(3) * scale, gap = arg(4) * scale;
                auto comp = std::make_shared<Composite>();
                auto addSub = [&](ShapeP s, bool d) {
                    Prim p;
                    p.shape = std::move(s);
                    p.Dark = d;
                    p.UpdateBox();
                    comp->Items.push_back(std::move(p));
                };
                addSub(std::make_shared<Circle>(c.Rot(rot), od / 2), true);
                if (id > 0) addSub(std::make_shared<Circle>(c.Rot(rot), id / 2), false);
                if (gap > 0) {
                    addSub(RectPoly(c.X, c.Y, od * 1.1, gap, rot), false);
                    addSub(RectPoly(c.X, c.Y, gap, od * 1.1, rot), false);
                }
                add(comp, true);
                break;
            }
            default:
                warn(su::Format("macro %s: unsupported primitive %d", name.c_str(), (int)code));
        }
    }
    return simplifyComposite(items);
}

}  // namespace gerber
