// Unit / integration tests (ported from the Go version).
// Run: gerberview_tests [filter]. Tests whose sample data is missing are skipped.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "../src/app/app.h"
#include "../src/gerber/layer.h"
#include "../src/gerber/macro.h"
#include "../src/render/render.h"
#include "../src/util/fileio.h"
#include "../src/util/png.h"
#include "../src/util/strutil.h"

using namespace app;
using gerber::Pt;

// ---- minimal test framework ----
struct TestCase {
    const char* name;
    std::function<void()> fn;
};
static std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}
struct Reg {
    Reg(const char* n, std::function<void()> f) { registry().push_back({n, std::move(f)}); }
};
struct Skip {
    std::string why;
};
struct Fail {
    std::string why;
};
static int g_errors = 0;
#define TEST(name)                       \
    static void name();                  \
    static Reg reg_##name(#name, name); \
    static void name()
#define FATAL(...) throw Fail{su::Format(__VA_ARGS__)}
#define ERROR(...)                                                \
    do {                                                          \
        g_errors++;                                               \
        std::printf("    error: %s\n", su::Format(__VA_ARGS__).c_str()); \
    } while (0)
#define SKIP_UNLESS(path) \
    if (!fio::Exists(path)) throw Skip{std::string("test data not present: ") + path}
#define LOG(...) std::printf("    %s\n", su::Format(__VA_ARGS__).c_str())

static bool approx(double a, double b) { return std::fabs(a - b) < 1e-6; }

// A host that does nothing; OK on every confirmation, runs Post() inline.
struct NullHost : Host {
    std::string folder;
    void Invalidate() override {}
    void SetTitle(const std::string&) override {}
    void SetCursor(Cursor) override {}
    std::vector<std::string> OpenFiles() override { return {}; }
    std::string OpenFolder(const std::string&) override { return folder; }
    std::string SaveFile(const std::string&, const std::string&, const std::string&, const std::string&) override {
        return "";
    }
    bool PickColor(RGBA, RGBA&) override { return false; }
    int Popup(const std::vector<MenuItem>&, int, int) override { return 0; }
    void Message(const std::string&, const std::string&) override {}
    void SetClipboard(const std::string&) override {}
    void Quit() override {}
    void Post(std::function<void()> f) override { f(); }
    void ShowFolder(const std::string&) override {}
    bool Confirm(const std::string&, const std::string&) override { return true; }
};
static NullHost nullHost;

static LayerP byName(App& a, const std::string& n) {
    for (auto& l : a.layers)
        if (l->L->Name == n) return l;
    return nullptr;
}

// ================= gerber =================

TEST(GerberBasics) {
    const char* src =
        "%FSLAX26Y26*%\n%MOMM*%\n%TF.FileFunction,Copper,L1,Top*%\n%AMTHERM*7,0,0,1.0,0.6,0.2,45*%\n%ADD10C,0.5*%\n"
        "%ADD11R,1X2*%\n%ADD12THERM*%\nG75*\nD10*\nX0Y0D02*\nX10000000Y0D01*\nG03X0Y10000000I-10000000J0D01*\nD11*\n"
        "X5000000Y5000000D03*\nD12*\nX1000000Y1000000D03*\nG36*\nX20000000Y0D02*\nX30000000Y0D01*\n"
        "X30000000Y10000000D01*\nX20000000Y0D01*\nG37*\n%LPC*%\nD10*\nX25000000Y3000000D03*\nM02*";
    auto l = gerber::ParseGerber(src, "t.gbr");
    if (!l->Warnings.empty()) FATAL("warnings: %s", su::Join(l->Warnings, "; ").c_str());
    auto c = l->Counts();
    if (c[gerber::Kind::Track] != 1 || c[gerber::Kind::Flash] != 3 || c[gerber::Kind::Region] != 1) FATAL("counts");
    auto st = std::dynamic_pointer_cast<gerber::Stroke>(l->Prims[0].shape);
    if (!st || st->Segs.size() != 2 || !st->Segs[1].Arc || !approx(st->Segs[1].R, 10) ||
        !approx(st->Segs[1].Sweep, gerber::kPi / 2))
        FATAL("stroke");
    if (gerber::Classify(*l).Type != gerber::LayerType::TopCopper) ERROR("class");
    if (l->Prims.back().Dark) ERROR("last flash should be clear");
    if (l->Apertures[12]->shape->Type() != gerber::ShapeType::Composite) ERROR("thermal macro should be a composite");
}

TEST(MacroExpr) {
    double v;
    std::string err;
    bool ok = gerber::EvalExpr("($1+2)x$2/4-1", {{1, 2.0}, {2, 3.0}}, v, err);
    if (!ok || !approx(v, 2)) FATAL("got %g %s", v, err.c_str());
}

TEST(ExcellonZeros) {
    std::string lz = "M48\nINCH,LZ\nT1C0.02\n%\nT1\nX01Y02\nM30\n";  // leading zeros kept -> trailing suppressed
    auto l = gerber::ParseExcellon(lz, "a.drl", {});
    Pt p = l->Prims[0].Off;
    if (!approx(p.X, 25.4) || !approx(p.Y, 50.8)) FATAL("LZ: %g,%g", p.X, p.Y);
    std::string tz = "M48\nMETRIC,TZ\nT1C0.8\n%\nT1\nX12500Y3000\nM30\n";  // trailing kept -> 3.3 from the right
    l = gerber::ParseExcellon(tz, "b.drl", {});
    p = l->Prims[0].Off;
    if (!approx(p.X, 12.5) || !approx(p.Y, 3)) FATAL("TZ: %g,%g", p.X, p.Y);
    gerber::DrillOptions o;
    o.Override = std::make_shared<gerber::DrillFormat>();
    o.Override->Metric = true;
    o.Override->Int = 4;
    o.Override->Dec = 2;
    o.Override->Zeros = 'L';
    l = gerber::ParseExcellon(tz, "b.drl", o);
    if (!approx(l->Prims[0].Off.X, 125)) FATAL("override: %g", l->Prims[0].Off.X);
}

TEST(AllegroDrill) {
    std::string drl =
        "%\n;LEADER: 12\n;HEADER:\n;T1  Holesize 1. = 12.000000 Tolerance = +0.000000/-0.000000 PLATED MILS Quantity = "
        "2\n;T2  Holesize 2. = 125.000000 Tolerance = +0.000000/-0.000000 NON_PLATED MILS Quantity = "
        "1\nG90\nT01\nX100000Y100000\nX200000\nT02\nX500000Y200000\nM30\n";
    gerber::DrillOptions o;
    o.NC = gerber::ParseNCParam("FORMAT                  2.5\nOUTPUT_UNITS            ENGLISH\nSUPPRESS_LEAD_ZEROES    YES\n");
    auto l = gerber::ParseExcellon(drl, "board-1-4.drl", o);
    if (l->Prims.size() != 3) FATAL("holes %d", (int)l->Prims.size());
    if (!approx(l->Tools[1]->Dia, 12 * 0.0254) || l->Tools[1]->Plated != "PTH" || l->Tools[2]->Plated != "NPTH")
        FATAL("tools");
    Pt p = l->Prims[1].Off;
    if (!approx(p.X, 50.8) || !approx(p.Y, 25.4)) FATAL("hole %g,%g", p.X, p.Y);
}

TEST(ClassifyNames) {
    using LT = gerber::LayerType;
    std::map<std::string, LT> cases = {
        {"board-F_Cu.gbr", LT::TopCopper},      {"board.GBL", LT::BottomCopper},   {"SILKSCREEN_TOP.art", LT::TopSilk},
        {"SOLDERMASK_BOTTOM.art", LT::BottomMask}, {"PASTEMASK_TOP.art", LT::TopPaste}, {"board-Edge_Cuts.gbr", LT::Outline},
        {"board.g3", LT::Inner},                {"L2_GND.art", LT::Inner},         {"TOP.art", LT::TopCopper},
        {"BOTTOM.art", LT::BottomCopper},       {"x_from_unitec_drl+gh", LT::Drill},
    };
    for (auto& kv : cases) {
        gerber::Layer l;
        l.Name = kv.first;
        auto got = gerber::Classify(l).Type;
        if (got != kv.second)
            ERROR("%s: got %s want %s", kv.first.c_str(), gerber::LayerTypeShort(got), gerber::LayerTypeShort(kv.second));
    }
}

// ================= render =================

TEST(RenderStress) {
    std::vector<std::string> files;
    for (auto root : {"/home/claude/deps/gerbv/test/inputs", "/home/claude/deps/gerbv/example",
                      "/home/claude/deps/tracespace/packages/fixtures"}) {
        if (!fio::IsDir(root)) continue;
        std::error_code ec;
        for (auto it = std::filesystem::recursive_directory_iterator(fio::P(root), ec);
             !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
            if (it->is_regular_file()) files.push_back(fio::U(it->path()));
    }
    if (files.empty()) throw Skip{"sample files not present"};
    std::mt19937 rng(1);
    int n = 0;
    for (auto& f : files) {
        std::string d;
        if (!fio::ReadFile(f, d) || d.empty() || d.size() > 4 << 20) continue;
        std::string bad = d;  // also feed a corrupted copy to the parsers
        for (size_t i = 0; i < bad.size() / 50 + 1; i++) bad[rng() % bad.size()] = char(rng() % 256);
        for (const std::string& data : {d, bad, d.substr(0, d.size() / 2)}) {
            std::vector<gerber::LayerP> ls = {gerber::ParseGerber(data, f), gerber::ParseExcellon(data, f, {})};
            for (auto& l : ls) {
                if (l->Box.IsEmpty()) continue;
                Pt c = l->Box.Center();
                for (int k = 0; k < 4; k++) {
                    render::View v;
                    v.W = 200 + rng() % 300;
                    v.H = 150 + rng() % 300;
                    v.Rot = rng() % 4;
                    v.Mirror = rng() % 2 == 0;
                    double span = std::max({l->Box.W(), l->Box.H(), 1e-3});
                    const double zoom[] = {0.5, 1, 20, 3000};
                    v.PPM = v.W / span * zoom[k];
                    v.CX = c.X + (double(rng()) / rng.max() - 0.5) * l->Box.W();
                    v.CY = c.Y + (double(rng()) / rng.max() - 0.5) * l->Box.H();
                    std::vector<uint8_t> cov;
                    render::LayerCoverage(*l, v, k == 2, cov);
                    n++;
                }
            }
        }
    }
    LOG("%d files, %d renders OK", (int)files.size(), n);
}

// ================= app =================

TEST(AlignPadToPad) {
    SKIP_UNLESS("/tmp/aligntest/A-F_Cu.gbr");
    App a(&nullHost);
    a.Resize(1400, 900);
    a.OpenPaths({"/tmp/aligntest/A-F_Cu.gbr", "/tmp/aligntest/B-F_Cu.gbr"});
    LayerP la, lb;
    int bi = 0;
    for (size_t i = 0; i < a.layers.size(); i++) {
        if (a.layers[i]->L->Name == "A-F_Cu.gbr") la = a.layers[i];
        else {
            lb = a.layers[i];
            bi = (int)i;
        }
    }
    a.ppm *= 4;  // zoom in so pads are well separated
    // select B (click its row name area) and start the align tool
    Rect lr = a.listRect();
    int y = lr.Y0 + (bi - a.listTop) * a.rowH() + a.rowH() / 2;
    a.MouseDown(lr.X0 + a.px(120), y, Button::Left, 0);
    a.MouseUp(lr.X0 + a.px(120), y, Button::Left, 0);
    a.KeyDown('L', 0);
    if (a.alignMove.size() != 1 || a.alignMove[0] != lb) FATAL("moving set wrong: %s", LayerNames(a.alignMove).c_str());
    // pick a flash near the view centre on B
    Pt ctr(a.cx, a.cy);
    const gerber::Prim* pb = nullptr;
    for (auto& p : lb->L->Prims)
        if (p.kind == gerber::Kind::Flash && (!pb || p.Off.Dist(ctr) < pb->Off.Dist(ctr))) pb = &p;
    Pt shift(0.1260 * 25.4, -0.0669 * 25.4);
    auto click = [&](Pt p) {
        double x, yy;
        a.toWin(p, x, yy);
        a.MouseMove(int(x + 2), int(yy - 1), 0);  // slightly off-centre: snapping must fix it
        a.MouseDown(int(x + 2), int(yy - 1), Button::Left, 0);
        a.MouseUp(int(x + 2), int(yy - 1), Button::Left, 0);
    };
    click(pb->Off);          // pad on the moving layer
    click(pb->Off - shift);  // the same pad on the reference layer
    if (const char* shot = std::getenv("SHOT")) {
        Image* img = a.Paint();
        png::Write(shot, img->Pix.data(), img->W, img->H, img->Stride);
    }
    Pt got = lb->Offset;
    if (std::fabs(got.X + shift.X) > 1e-6 || std::fabs(got.Y + shift.Y) > 1e-6)
        FATAL("offset %g,%g want %g,%g", got.X, got.Y, -shift.X, -shift.Y);
    if (la->Offset != Pt()) FATAL("reference layer moved");
    a.Paint();
    a.KeyDown('Z', ModCtrl);
    if (lb->Offset != Pt()) FATAL("undo failed");
    LOG("aligned: offset %.4f, %.4f mm", got.X, got.Y);
}

TEST(DiffAutoPair) {
    std::string dir = "/tmp/difftest/DIFF";
    SKIP_UNLESS(dir);
    App a(&nullHost);
    a.Resize(1400, 900);
    a.OpenPaths({dir});
    a.Command(cmdDiffAuto);
    // short names follow the Allegro/CAM table: cc = top copper (CS), cs = bottom copper (PS)
    std::map<std::string, std::string> want = {{"cc", "_CS"},   {"cs", "_PS"},          {"wc", "_SSCS"}, {"ws", "_SSPS"},
                                               {"mc", "_SMCS"}, {"ms", "_SMPS"},        {"past", "_SPCS"},
                                               {"box", "_BOARD_GEOM"}, {"drl", "-1-4"}, {"npth", "_nplt"}};
    if (a.pairs.size() != want.size()) FATAL("got %d pairs", (int)a.pairs.size());
    for (auto& p : a.pairs) {
        if (p.Red->Group != 1 || p.Yellow->Group != 2 || !su::Contains(su::ToLower(p.Yellow->L->Name), "waived"))
            ERROR("wrong colours: %s / %s", p.Red->L->Name.c_str(), p.Yellow->L->Name.c_str());
        if (!su::Contains(p.Yellow->L->Name, want[p.Red->L->Name]))
            ERROR("%s paired with %s", p.Red->L->Name.c_str(), p.Yellow->L->Name.c_str());
    }
    if (a.pairs[0].Red->Color != diffRed || a.pairs[0].Yellow->Opacity != diffYellowOpacity)
        ERROR("diff colours not applied");
}

TEST(PairPanelVsBoard) {
    SKIP_UNLESS("/tmp/paneltest/mapping.txt");
    std::string mt;
    fio::ReadFile("/tmp/paneltest/mapping.txt", mt);
    std::map<std::string, std::string> want;
    for (auto& line : su::Split(mt, "\n")) {
        auto f = su::Fields(line);
        if (f.size() >= 2) want[f[0]] = f[1];
    }
    for (int mode : {0, 1}) {  // 0 = automatic, 1 = dragged area
        App a(&nullHost);
        a.Resize(1400, 900);
        a.OpenPaths({"/tmp/paneltest/DIFF"});
        Pt of(0.13 * 25.4, -0.08 * 25.4);
        gerber::BBox yb;
        for (auto& l : a.layers) {
            if (su::HasPrefix(l->L->Name, "VPC") && !l->L->IsDrill) {
                l->Offset = of * -1;  // as if aligned with the L tool
                yb.AddBox(l->L->Box.Offset(l->Offset));
            }
        }
        if (mode == 0) a.Command(cmdDiffAuto);
        else a.KeyDown('D', 0);
        if (mode == 1) {
            if (!a.diffPicking) FATAL("expected area picking");
            Pt c = yb.Center();  // user drags around the single yellow board, a bit inside
            a.regionPicked({c.X - yb.W() * 0.4, c.Y - yb.H() * 0.4}, {c.X + yb.W() * 0.4, c.Y + yb.H() * 0.4});
        }
        int bad = 0;
        for (auto& p : a.pairs)
            if (want[p.Red->L->Name] != p.Yellow->L->Name) bad++;
        if (bad > 0 || a.pairs.size() != want.size())
            ERROR("mode %d: %d wrong, %d/%d paired", mode, bad, (int)a.pairs.size(), (int)want.size());
    }
}

TEST(DesignLabels) {
    struct C {
        const char* dir;
        const char* a;
        const char* b;
    };
    for (auto c : {C{"/tmp/lbltest/DIFF VPC0243-6-F .vs VPC0399-6U-F", "VPC0243", "VPC0399"},
                   C{"/tmp/lbltest2/DIFF", "VPC0243", "VPC0399"}}) {
        SKIP_UNLESS(c.dir);
        App a(&nullHost);
        a.Resize(1200, 800);
        a.OpenPaths({c.dir});
        a.Command(cmdDiffAuto);
        std::string r, y;
        a.designLabels(r, y);
        if (!((r == c.a && y == c.b) || (r == c.b && y == c.a))) ERROR("%s: got %s / %s", c.dir, r.c_str(), y.c_str());
        LOG("%s: red=%s green=%s, %d pairs", c.dir, r.c_str(), y.c_str(), (int)a.pairs.size());
    }
}

TEST(VpcRegex) {
    auto v = VpcIn("VPC0243-6U-F_SSCS.art xVPC1 vpc_0399 VPC-12345678");
    if (v.size() != 3 || v[0] != "VPC0243" || v[1] != "VPC0399" || v[2] != "VPC123456")
        FATAL("got %s", su::Join(v, ",").c_str());
}

TEST(LayerNameTable) {
    std::string dir = "/tmp/tabletest/DIFF";
    SKIP_UNLESS(dir);
    App a(&nullHost);
    a.Resize(1400, 900);
    a.OpenPaths({dir});
    a.Command(cmdDiffAuto);
    std::map<std::string, std::string> want = {
        {"drl", "-1-8.drl"}, {"wc", "_SSCS"}, {"ws", "_SSPS"}, {"mc", "_SMCS"},  {"cc", "_CS"},    {"cs", "_PS"},
        {"l2", "_l2"},       {"l3", "_l3"},   {"l4", "_l4"},   {"l5", "_l5"},    {"l6", "_l6"},    {"l7", "_l7"},
        {"past", "_SPCS"},   {"pasb", "_SPPS"}, {"ms", "_SMPS"}, {"mspx", "_SMPS"}};
    std::map<std::string, bool> paired;
    for (auto& p : a.pairs) {
        std::string s = p.Red->L->Name, l = p.Yellow->L->Name;
        if (su::HasPrefix(s, "AM33")) std::swap(s, l);
        paired[s] = paired[l] = true;
        auto it = want.find(s);
        if (it == want.end() || !su::Contains(l, it->second)) ERROR("%s paired with %s", s.c_str(), l.c_str());
    }
    if (paired["mcpx"] || paired["AM33_REV2_1-2_ASPS.art"]) ERROR("mcpx / ASPS should stay unpaired");
    if (paired["ms"] == paired["mspx"]) ERROR("exactly one of ms / mspx should pair with SMPS");
    if (a.pairs.size() != 15) ERROR("got %d pairs, want 15", (int)a.pairs.size());
}

static void setEnv(const char* k, const std::string& v) {
#ifdef _WIN32
    _putenv_s(k, v.c_str());
#else
    setenv(k, v.c_str(), 1);
#endif
}

TEST(SettingsTwoWindows) {
    std::string dir = su::PathJoin(fio::TempDir(), "gv_settings_test");
    fio::MkdirAll(dir);
    setEnv("HOME", dir);
    setEnv("XDG_CONFIG_HOME", dir);
    setEnv("APPDATA", dir);
    fio::Remove(SettingsPath());
    {
        App a(&nullHost), b(&nullHost);
        a.diffOutDir = "C:\\Diffs";
        a.saveSettings();
        a.Close();
        b.units = "inch";  // B changes something else
        b.Close();
    }
    App c(&nullHost);
    if (c.diffOutDir != "C:\\Diffs" || c.units != "inch")
        FATAL("got folder %s units %s", c.diffOutDir.c_str(), c.units.c_str());
    // a still-open window picks up the change
    App d(&nullHost), e(&nullHost);
    d.diffOutDir = "D:\\Other";
    d.saveSettings();
    e.syncFromDisk();
    if (e.diffOutDir != "D:\\Other") FATAL("open window did not pick up the new folder: %s", e.diffOutDir.c_str());
    // layer_name_map survives a save
    std::string s;
    fio::ReadFile(SettingsPath(), s);
    s = su::ReplaceAll(s, "\n}", ",\n  \"layer_name_map\": {\"gnd\": \"l2\"}\n}");
    fio::WriteFile(SettingsPath(), s);
    App f(&nullHost);
    f.units = "mm";
    f.saveSettings();
    Settings rs;
    ReadSettingsFile(rs);
    if (rs.LayerNameMap["gnd"] != "l2") FATAL("layer_name_map lost");
    if (f.layerMap()["gnd"].at(0) != "l2") FATAL("layer_name_map not applied");
    fio::Remove(SettingsPath());
}

TEST(SnapToCentres) {
    SKIP_UNLESS("/tmp/snaptest/pads.gbr");
    App a(&nullHost);
    a.Resize(1200, 800);
    a.OpenPaths({"/tmp/snaptest/pads.gbr"});
    a.ppm = 40;
    a.cx = 20;
    a.cy = 10;
    auto all = [](const Layer*) { return true; };
    struct C {
        const char* name;
        Pt cursor, want;
    };
    for (auto c : {C{"polygon pad, cursor near its corner", {10.9, 10.42}, {10, 10}},
                   C{"flashed rect pad, cursor near corner", {20.45, 10.9}, {20, 10}},
                   C{"painted finger (stroke), near its end", {30.1, 10.9}, {30, 10}}}) {
        double x, y;
        a.toWin(c.cursor, x, y);
        Pt got = a.snapPoint((int)std::lround(x), (int)std::lround(y), 0, all);
        if (got.Dist(c.want) > 1e-6) ERROR("%s: snapped to %g,%g", c.name, got.X, got.Y);
    }
    double x, y;
    a.toWin({10.95, 10.45}, x, y);  // Ctrl: corners
    Pt got = a.snapPoint((int)std::lround(x), (int)std::lround(y), ModCtrl, all);
    if (got.Dist({11, 10.5}) > 1e-6) ERROR("ctrl: snapped to %g,%g, want corner 11,10.5", got.X, got.Y);
    a.toWin({15, 14}, x, y);  // on the big pour, away from pads: no jump to the pour's centre
    a.snapPoint((int)std::lround(x), (int)std::lround(y), 0, all);
    if (a.hasSnap) ERROR("snapped on an empty pour area");
}

TEST(AlignReferenceSnapsToMatchingPad) {
    SKIP_UNLESS("/tmp/snap2/mov_cu.gbr");
    App a(&nullHost);
    a.Resize(1200, 800);
    a.OpenPaths({"/tmp/snap2/ref_cu.gbr", "/tmp/snap2/ref_mask.gbr", "/tmp/snap2/ref_silk.gbr", "/tmp/snap2/mov_cu.gbr"});
    a.ppm = 60;
    a.cx = 10.5;
    a.cy = 10;
    for (size_t i = 0; i < a.layers.size(); i++) {
        a.layers[i]->Sel = a.layers[i]->L->Name == "mov_cu.gbr";
        if (a.layers[i]->Sel) a.active = (int)i;
    }
    a.startAlign();
    auto click = [&](Pt p) {
        double x, y;
        a.toWin(p, x, y);
        int xi = (int)std::lround(x), yi = (int)std::lround(y);
        a.MouseMove(xi, yi, 0);
        a.MouseDown(xi, yi, Button::Left, 0);
        a.MouseUp(xi, yi, Button::Left, 0);
    };
    click({10.55, 11.1});  // near a corner of the moving finger (centre 10.3, 10.2)
    click({9.72, 10.98});  // right on the reference finger corner / silk line midpoint
    LayerP mov = byName(a, "mov_cu.gbr");
    if (mov->Offset.Dist({-0.3, -0.2}) > 1e-6) FATAL("offset %g,%g, want -0.3,-0.2", mov->Offset.X, mov->Offset.Y);
}

TEST(AlignDrillToDrill) {
    std::string dir = "/tmp/difftest/DIFF";
    SKIP_UNLESS(dir);
    App a(&nullHost);
    a.Resize(1400, 900);
    a.OpenPaths({dir});
    Pt shift(2.5, -1.3);
    for (size_t i = 0; i < a.layers.size(); i++) {
        auto& l = a.layers[i];
        l->Sel = su::HasPrefix(l->L->Name, "VPC");
        if (l->Sel) {
            l->Offset = shift;  // the moving design starts misaligned
            a.active = (int)i;
        }
    }
    a.KeyDown('L', 0);
    if (!a.alignDrillMove || !a.alignDrillRef) FATAL("drill layers not found");
    if (!su::HasSuffix(a.alignDrillMove->L->Name, "-1-4.drl") || a.alignDrillRef->L->Name != "drl")
        FATAL("picked %s / %s", a.alignDrillMove->L->Name.c_str(), a.alignDrillRef->L->Name.c_str());
    int vis = 0;
    for (auto& l : a.layers)
        if (l->Visible) vis++;
    if (vis != 2) FATAL("%d layers visible in drill mode, want 2", vis);
    Pt h = a.alignDrillRef->L->Prims[a.alignDrillRef->L->Prims.size() / 2].Off;
    a.ppm = 30;
    a.cx = h.X + 1;
    a.cy = h.Y;
    auto click = [&](Pt p) {
        double x, y;
        a.toWin(p, x, y);
        int xi = (int)std::lround(x) + 2, yi = (int)std::lround(y) - 1;  // slightly off the centre
        a.MouseMove(xi, yi, 0);
        a.MouseDown(xi, yi, Button::Left, 0);
        a.MouseUp(xi, yi, Button::Left, 0);
    };
    click(h + shift);  // via on the moving (red) drill
    click(h);          // same via on the reference (blue) drill
    for (auto& l : a.layers) {
        if (l->Sel && l->Offset.Len() > 1e-6) FATAL("%s offset %g,%g, want 0", l->L->Name.c_str(), l->Offset.X, l->Offset.Y);
        if (!l->Visible) FATAL("%s still hidden after aligning", l->L->Name.c_str());
    }
    if (a.tool != Tool::Pan || a.alignSavedOn) FATAL("align mode not finished");
}

TEST(AlignFindsGerberDrillLayers) {
    std::string dir = "/tmp/gbrdrill";
    SKIP_UNLESS(dir);
    App a(&nullHost);
    a.Resize(1400, 900);
    a.OpenPaths({dir});
    for (size_t i = 0; i < a.layers.size(); i++) {
        auto& l = a.layers[i];
        l->Sel = su::HasPrefix(l->L->Name, "VPC0243-6U-F");
        if (l->Sel) a.active = (int)i;
    }
    a.KeyDown('L', 0);
    if (!a.alignDrillMove || !a.alignDrillRef) FATAL("drill layers not found");
    if (a.alignDrillMove->L->Name != "VPC0243-6U-F_DRILL.art" ||
        a.alignDrillRef->L->Name != "VPC0243-8U-N2_v88c016_from_unitec_drl+gh")
        FATAL("picked %s / %s", a.alignDrillMove->L->Name.c_str(), a.alignDrillRef->L->Name.c_str());
    for (auto& l : a.layers)
        if (l->Visible != (l == a.alignDrillMove || l == a.alignDrillRef))
            ERROR("%s visible=%d", l->L->Name.c_str(), (int)l->Visible);
    a.KeyDown(KeyEscape, 0);
    for (auto& l : a.layers)
        if (!l->Visible) ERROR("%s still hidden after Esc", l->L->Name.c_str());
}

TEST(DiffExportEndToEnd) {
    std::string dir = "/tmp/difftest/DIFF";
    SKIP_UNLESS(dir);
    std::string out = su::PathJoin(fio::TempDir(), "gv_diff_export_test");
    fio::MkdirAll(out);
    NullHost h;
    h.folder = out;
    App a(&h);
    a.Resize(1400, 900);
    a.diffAskFolder = true;  // the null host's OpenFolder returns `out`
    a.diffOpenAfter = false;
    a.diffRes = 1000;
    a.OpenPaths({dir});
    a.Command(cmdDiffAuto);
    Rect c = a.canvasRect();
    a.exportDiffWindow(Rect(c.X0 + c.Dx() / 4, c.Y0 + c.Dy() / 4, c.X0 + c.Dx() * 3 / 4, c.Y0 + c.Dy() * 3 / 4));
    a.WaitIdle();
    if (a.lastDiffDir.empty()) FATAL("no export folder");
    int pngs = 0;
    for (auto& f : fio::ReadDir(a.lastDiffDir))
        if (su::HasSuffix(f, ".png")) pngs++;
    if (pngs != (int)a.pairs.size()) FATAL("%d images for %d pairs", pngs, (int)a.pairs.size());
    if (!fio::Exists(su::PathJoin(a.lastDiffDir, "report.html")) || !fio::Exists(su::PathJoin(a.lastDiffDir, "report.csv")))
        FATAL("reports missing");
    LOG("%d images in %s", pngs, a.lastDiffDir.c_str());
}

TEST(PaintAllModes) {
    std::string dir = "/tmp/difftest/DIFF";
    SKIP_UNLESS(dir);
    App a(&nullHost);
    a.SetScale(1.25);
    a.Resize(1300, 850);
    a.OpenPaths({dir});
    for (int cmd : {cmdOutline, cmdMirror, cmdRotate, cmdTransparent, cmdBg2, cmdUnits, cmdHelpKeys, cmdShowLayerMap,
                    cmdShowSettings, cmdLayerInfo, cmdApertures, cmdToolMeasure}) {
        a.Command(cmd);
        a.Paint();
    }
    a.Command(cmdDiffAuto);
    a.Paint();
    a.Command(cmdDiffNext);
    a.Paint();
    auto mb = a.MenuBar();
    if (mb.size() != 7) FATAL("menu bar has %d menus", (int)mb.size());
    if (const char* shot = std::getenv("SHOT")) {
        Image* img = a.Paint();
        png::Write(shot, img->Pix.data(), img->W, img->H, img->Stride);
    }
}

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int failed = 0, skipped = 0, passed = 0;
    for (auto& t : registry()) {
        if (filter && !std::strstr(t.name, filter)) continue;
        std::printf("=== %s\n", t.name);
        std::fflush(stdout);
        int before = g_errors;
        try {
            t.fn();
            if (g_errors > before) {
                std::printf("--- FAIL %s\n", t.name);
                failed++;
            } else {
                std::printf("--- ok   %s\n", t.name);
                passed++;
            }
        } catch (const Skip& s) {
            std::printf("--- skip %s (%s)\n", t.name, s.why.c_str());
            skipped++;
        } catch (const Fail& f) {
            std::printf("    fatal: %s\n--- FAIL %s\n", f.why.c_str(), t.name);
            failed++;
        } catch (const std::exception& e) {
            std::printf("    exception: %s\n--- FAIL %s\n", e.what(), t.name);
            failed++;
        }
        std::fflush(stdout);
    }
    std::printf("\n%d passed, %d failed, %d skipped\n", passed, failed, skipped);
    return failed ? 1 : 0;
}
