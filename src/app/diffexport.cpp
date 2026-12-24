// Rendering the diff images (one PNG per layer pair) and the reports.
#include <algorithm>
#include <cmath>
#include <ctime>
#include <thread>

#include "../util/fileio.h"
#include "../util/png.h"
#include "../util/strutil.h"
#include "app.h"

namespace app {

namespace {

struct DiffJob {
    int idx = 0;
    gerber::LayerP red, yellow;
    Pt redOff, yelOff;
    std::string redName, yelName, redShort, yelShort;
    std::string redDesign, yelDesign;  // e.g. VPC0243
    double score = 0;
    bool manual = false;
};

struct DiffResult {
    DiffJob job;
    std::string file;
    double onlyRed = 0, onlyYel = 0, both = 0;  // mm^2
    std::string err;
};

struct ReportMeta {
    std::string redDesign, yelDesign;
    BBox window;
    std::string units;
    int W = 0, H = 0;
    double ppm = 0;
    bool mirror = false;
    int rot = 0;
    std::string how;
    std::vector<std::string> unpaired;
};

// colours as they appear in the images (red 100 %, yellow 40 % on top, black background)
const RGBA colOverlap = Rgb(255, 102, 0);  // both designs: red + 40 % yellow
const RGBA colOnlyRed = Rgb(255, 0, 0);
const RGBA colOnlyYell = Rgb(102, 102, 0);  // 40 % yellow on black (looks olive / green)

std::string timeStr(const char* fmt) {
    std::time_t t = std::time(nullptr);
    std::tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[64];
    std::strftime(buf, sizeof buf, fmt, &tmv);
    return buf;
}

render::View shifted(render::View v, Pt off) {
    v.CX -= off.X;
    v.CY -= off.Y;
    return v;
}

void drawDiffHeader(Image& img, int hb, const DiffJob& j, const DiffResult& r) {
    int Wd = img.W;
    FillRect(img, Rect(0, 0, Wd, hb), Rgb(28, 29, 32));
    FillRect(img, Rect(0, hb - 2, Wd, hb), Rgb(70, 72, 78));
    auto big = LoadFont("regular", hb * 0.26);
    auto mid = LoadFont("regular", hb * 0.18);
    auto smallF = LoadFont("regular", hb * 0.15);
    Rect clip(0, 0, Wd, hb);
    RGBA grey = Rgb(200, 200, 205);
    int pad = hb / 9;
    // line 1: the two layers in the colours they have in the picture
    int y1 = pad + big->Ascent;
    int x = pad;
    x = big->Draw(img, x, y1, su::Format("#%02d  ", j.idx + 1), grey, clip);
    x = big->Draw(img, x, y1, j.redName, colOnlyRed, clip);
    x = big->Draw(img, x, y1, "   vs   ", grey, clip);
    big->Draw(img, x, y1, j.yelName, colOnlyYell, clip);
    // line 2: legend
    int y2 = y1 + big->Descent + pad + mid->Ascent;
    int sw = mid->Ascent;
    x = pad;
    struct Item {
        RGBA c;
        std::string text;
    };
    for (const Item& it : {Item{colOverlap, "orange = 100 % overlap (in both)"},
                           Item{colOnlyRed, "red = only in " + j.redDesign},
                           Item{colOnlyYell, "green = only in " + j.yelDesign}}) {
        FillRect(img, Rect(x, y2 - sw, x + sw, y2), it.c);
        x = mid->Draw(img, x + sw + sw / 2, y2, it.text, grey, clip) + sw * 2;
    }
    // line 3: areas
    std::string verdict = r.onlyRed + r.onlyYel < 1e-9 ? "no difference at this resolution" : "differences found";
    std::string line3 = su::Format(
        "overlap: %.3f mm\xC2\xB2   \xC2\xB7   only red: %.4f mm\xC2\xB2   \xC2\xB7   only green: %.4f mm\xC2\xB2   "
        "\xC2\xB7   %s",
        r.both, r.onlyRed, r.onlyYel, verdict.c_str());
    smallF->Draw(img, pad, y2 + mid->Descent + pad * 2 / 3 + smallF->Ascent, line3, Rgb(160, 162, 168), clip);
}

DiffResult renderOneDiff(const DiffJob& j, const render::View& v, const std::string& out) {
    DiffResult res;
    res.job = j;
    std::vector<uint8_t> covR, covY;
    render::LayerCoverage(*j.red, shifted(v, j.redOff), false, covR);
    render::LayerCoverage(*j.yellow, shifted(v, j.yelOff), false, covY);
    int hb = DiffHeaderH(v.W);
    Image img(v.W, v.H + hb);
    long onlyR = 0, onlyY = 0, both = 0;
    uint32_t ya = (uint32_t)std::lround(diffYellowOpacity * 256);
    for (int y = 0; y < v.H; y++) {
        uint8_t* row = img.At(0, y + hb);
        for (int x = 0; x < v.W; x++) {
            size_t i = (size_t)y * v.W + x;
            uint32_t cr = covR[i], cy = covY[i];
            if (cr >= 128 && cy >= 128) both++;
            else if (cr >= 128) onlyR++;
            else if (cy >= 128) onlyY++;
            // black background, red at 100 %, yellow at 40 % on top
            uint32_t r = 0, g = 0, b = 0;
            if (cr > 0) r = 255 * cr / 255;
            if (cy > 0) {
                uint32_t al = cy * ya / 255;  // 0..~102
                r = (r * (256 - al) + 255 * al) >> 8;
                g = (g * (256 - al) + 255 * al) >> 8;
                b = (b * (256 - al)) >> 8;
            }
            uint8_t* o = row + x * 4;
            o[0] = uint8_t(r);
            o[1] = uint8_t(g);
            o[2] = uint8_t(b);
            o[3] = 255;
        }
    }
    double px = 1 / (v.PPM * v.PPM);
    res.onlyRed = onlyR * px;
    res.onlyYel = onlyY * px;
    res.both = both * px;
    drawDiffHeader(img, hb, j, res);
    res.file = su::Format("%02d_%s_%s__vs__%s_%s.png", j.idx + 1, SafeName(j.redDesign).c_str(),
                          SafeName(j.redShort).c_str(), SafeName(j.yelDesign).c_str(), SafeName(j.yelShort).c_str());
    if (!png::Write(su::PathJoin(out, res.file), img.Pix.data(), img.W, img.H, img.Stride, 1))
        res.err = "could not write " + res.file;
    return res;
}

std::vector<DiffResult> renderDiffJobs(const std::vector<DiffJob>& jobs, const render::View& v, const std::string& out,
                                       const std::function<void()>& progress) {
    std::vector<DiffResult> results(jobs.size());
    long long perJob = (long long)v.W * (v.H + DiffHeaderH(v.W)) * 7;
    int par = (int)((500LL << 20) / std::max(perJob, 1LL));
    int ncpu = std::max(1, (int)std::thread::hardware_concurrency());
    par = std::max(1, std::min(par, std::min(4, ncpu)));
    std::atomic<size_t> next{0};
    auto worker = [&]() {
        for (;;) {
            size_t i = next.fetch_add(1);
            if (i >= jobs.size()) return;
            try {
                results[i] = renderOneDiff(jobs[i], v, out);
            } catch (const std::exception& e) {
                results[i].job = jobs[i];
                results[i].err = e.what();
            } catch (...) {
                results[i].job = jobs[i];
                results[i].err = "unknown error";
            }
            progress();
        }
    };
    std::vector<std::thread> th;
    for (int i = 1; i < std::min(par, (int)jobs.size()); i++) th.emplace_back(worker);
    worker();
    for (auto& t : th) t.join();
    return results;
}

std::string htmlEsc(const std::string& s) {
    std::string r;
    for (char c : s) {
        switch (c) {
            case '<': r += "&lt;"; break;
            case '>': r += "&gt;"; break;
            case '&': r += "&amp;"; break;
            case '\'': r += "&#39;"; break;
            case '"': r += "&#34;"; break;
            default: r += c;
        }
    }
    return r;
}

std::string csvField(const std::string& f) {
    bool need = !f.empty() && (f.find_first_of(",\"\r\n") != std::string::npos || f[0] == ' ' || f[0] == '\t');
    if (!need) return f;
    return "\"" + su::ReplaceAll(f, "\"", "\"\"") + "\"";
}

std::string writeReports(const std::string& out, const std::vector<DiffResult>& results, const ReportMeta& m) {
    std::vector<DiffResult> sorted = results;
    std::stable_sort(sorted.begin(), sorted.end(), [](const DiffResult& a, const DiffResult& b) {
        return a.onlyRed + a.onlyYel > b.onlyRed + b.onlyYel;
    });
    // CSV
    std::string cb;
    auto row = [&](const std::vector<std::string>& f) {
        for (size_t i = 0; i < f.size(); i++) cb += (i ? "," : "") + csvField(f[i]);
        cb += "\n";
    };
    row({"pair", "red_layer", "yellow_layer", "match_percent", "only_red_mm2", "only_yellow_mm2", "both_mm2",
         "difference", "image"});
    for (auto& r : results) {
        std::string diff = r.onlyRed + r.onlyYel < 1e-9 ? "no" : "yes";
        if (!r.err.empty()) diff = "error: " + r.err;
        row({std::to_string(r.job.idx + 1), r.job.redName, r.job.yelName, su::Format("%.1f", r.job.score * 100),
             su::Format("%.5f", r.onlyRed), su::Format("%.5f", r.onlyYel), su::Format("%.4f", r.both), diff, r.file});
    }
    if (!fio::WriteFile(su::PathJoin(out, "report.csv"), cb)) return "could not write report.csv in " + out;

    // HTML
    std::string now = timeStr("%Y-%m-%d %H:%M");
    std::string h;
    h += "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Gerber diff " + htmlEsc(now) + "</title>\n";
    h += "<style>\n"
         "body{font-family:Segoe UI,Arial,sans-serif;background:#1e1f22;color:#e3e3e3;margin:24px}\n"
         "h1{font-size:20px;margin:0 0 4px} .meta{color:#9a9ca3;font-size:13px;margin-bottom:16px}\n"
         "table{border-collapse:collapse;width:100%} td,th{border-bottom:1px solid "
         "#3a3b40;padding:8px;vertical-align:top;font-size:13px;text-align:left}\n"
         "th{color:#9a9ca3;font-weight:600} img{width:420px;border:1px solid #3a3b40;background:#000}\n"
         ".red{color:#ff3030}.yel{color:#8c8c10}.ok{color:#6c6}.diff{color:#ffb040;font-weight:600}.num{font-variant-"
         "numeric:tabular-nums}\n"
         "</style></head><body>\n";
    h += "<h1>Gerber layer comparison: <span class=\"red\">" + htmlEsc(m.redDesign) + "</span> vs <span class=\"yel\">" +
         htmlEsc(m.yelDesign) + "</span></h1>\n";
    h += su::Format("<div class=\"meta\">%s &nbsp;\xC2\xB7&nbsp; window X %.4f \xE2\x80\xA6 %.4f, Y %.4f \xE2\x80\xA6 "
                    "%.4f mm (%.3f \xC3\x97 %.3f mm) &nbsp;\xC2\xB7&nbsp; %d \xC3\x97 %d px (%.1f px/mm)%s<br>\n",
                    now.c_str(), m.window.MinX, m.window.MaxX, m.window.MinY, m.window.MaxY, m.window.W(),
                    m.window.H(), m.W, m.H, m.ppm, m.mirror ? " \xC2\xB7 bottom view (mirrored)" : "");
    h += "<span style=\"color:#ff6600\">\xE2\x96\xA0 orange = 100% overlap (in both)</span> &nbsp; <span "
         "class=\"red\">\xE2\x96\xA0 red = only in " +
         htmlEsc(m.redDesign) + "</span> &nbsp; <span class=\"yel\">\xE2\x96\xA0 green = only in " +
         htmlEsc(m.yelDesign) + "</span><br>\n";
    h += "Grouping: " + htmlEsc(m.how) + ". Sorted by amount of difference.</div>\n";
    h += "<table><tr><th>#</th><th>Image (click for full size)</th><th>Layers</th><th class=\"num\">Only red</th><th "
         "class=\"num\">Only yellow</th><th>Result</th></tr>\n";
    for (auto& r : sorted) {
        std::string res = r.onlyRed + r.onlyYel > 1e-9 ? "<span class=\"diff\">differences</span>"
                                                       : "<span class=\"ok\">no difference</span>";
        std::string img;
        if (!r.err.empty()) res = "<span class=\"diff\">error: " + htmlEsc(r.err) + "</span>";
        else img = "<a href=\"" + htmlEsc(r.file) + "\"><img src=\"" + htmlEsc(r.file) + "\" loading=\"lazy\"></a>";
        std::string match = r.job.manual ? "paired manually"
                                         : su::Format("auto-paired, %.0f%% shape overlap", r.job.score * 100);
        h += su::Format("<tr><td>%d</td><td>", r.job.idx + 1) + img + "</td><td><span class=\"red\">" +
             htmlEsc(r.job.redName) + "</span><br><span class=\"yel\">" + htmlEsc(r.job.yelName) +
             "</span><br><span class=\"meta\">" + match + "</span></td>" +
             su::Format("<td class=\"num\">%.4f mm\xC2\xB2</td><td class=\"num\">%.4f mm\xC2\xB2</td>", r.onlyRed,
                        r.onlyYel) +
             "<td>" + res + "</td></tr>\n";
    }
    h += "</table>\n";
    if (!m.unpaired.empty()) {
        h += "<h1 style=\"margin-top:24px\">Layers without a partner</h1><div class=\"meta\">";
        for (auto& u : m.unpaired) h += htmlEsc(u) + "<br>";
        h += "</div>";
    }
    h += "</body></html>\n";
    if (!fio::WriteFile(su::PathJoin(out, "report.html"), h)) return "could not write report.html in " + out;
    return "";
}

}  // namespace

std::string SafeName(std::string s) {
    s = su::TrimSuffix(s, su::Ext(s));
    for (auto& c : s)
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
            c == '|' || c == ' ')
            c = '_';
    if (s.size() > 60) {
        s.resize(60);
        // don't cut a UTF-8 sequence in half
        while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
        if (!s.empty() && (static_cast<unsigned char>(s.back()) & 0x80)) s.pop_back();
    }
    if (s.empty()) s = "layer";
    return s;
}

int DiffHeaderH(int w) { return std::max(110, w / 19); }

// Renders every pair inside the window-coordinate rectangle r (in the background).
void App::exportDiffWindow(Rect r) {
    if (diffBusy.load()) {
        host->Message(AppName, "A diff export is still running \xE2\x80\x93 please wait for it to finish.");
        return;
    }
    if (pairs.empty()) {
        host->Message(AppName, "There are no layer pairs to compare. Press D to pair the two designs first.");
        return;
    }
    Rect c = canvasRect();
    r = r.Intersect(c);
    if (r.Dx() < 4 || r.Dy() < 4) return;
    // remember the window (in board coordinates) so it stays drawn
    Pt w0 = toWorld(r.X0, r.Y0), w1 = toWorld(r.X1, r.Y1);
    diffWin[0] = w0;
    diffWin[1] = w1;
    hasDiffWin = true;
    invalidate();

    std::string parent = diffOutputFolder();
    if (parent.empty()) return;
    std::string redD, yelD;
    designLabels(redD, yelD);
    double k = double(diffRes) / std::max(r.Dx(), r.Dy());
    int Wd = (int)std::lround(r.Dx() * k), Hd = (int)std::lround(r.Dy() * k);
    if ((double)Wd * Hd > 80e6) {  // keep memory sane
        double f = std::sqrt(80e6 / ((double)Wd * Hd));
        k *= f;
        Wd = int(Wd * f);
        Hd = int(Hd * f);
    }
    Pt ctr = view().ToWorld((r.X0 + r.X1) / 2.0 - c.X0, (r.Y0 + r.Y1) / 2.0 - c.Y0);
    render::View v;
    v.CX = ctr.X;
    v.CY = ctr.Y;
    v.PPM = ppm * k;
    v.Mirror = mirror;
    v.Rot = rot;
    v.W = Wd;
    v.H = Hd;
    BBox wb;
    wb.Add(w0);
    wb.Add(w1);

    std::string out = su::PathJoin(parent, "GerberDiff_" + SafeName(redD) + "_vs_" + SafeName(yelD) + "_" +
                                               timeStr("%Y-%m-%d_%H%M%S"));
    if (!fio::MkdirAll(out)) {
        host->Message("Diff export failed", "Could not create the folder\n" + out);
        return;
    }
    std::vector<DiffJob> jobs;
    for (size_t i = 0; i < pairs.size(); i++) {
        const DiffPair& p = pairs[i];
        DiffJob j;
        j.idx = (int)i;
        j.red = p.Red->L;
        j.yellow = p.Yellow->L;
        j.redOff = p.Red->Offset;
        j.yelOff = p.Yellow->Offset;
        j.redName = p.Red->L->Name;
        j.yelName = p.Yellow->L->Name;
        j.redShort = shortName(p.Red);
        j.yelShort = shortName(p.Yellow);
        j.redDesign = redD;
        j.yelDesign = yelD;
        j.score = p.Score;
        j.manual = p.Manual;
        jobs.push_back(j);
    }
    std::set<Layer*> paired;
    for (auto& p : pairs) {
        paired.insert(p.Red.get());
        paired.insert(p.Yellow.get());
    }
    ReportMeta meta;
    meta.redDesign = redD;
    meta.yelDesign = yelD;
    meta.window = wb;
    meta.units = units;
    meta.W = Wd;
    meta.H = Hd;
    meta.ppm = v.PPM;
    meta.mirror = mirror;
    meta.rot = rot;
    meta.how = diffHow;
    for (auto& l : layers)
        if (l->Group != 0 && !paired.count(l.get()))
            meta.unpaired.push_back(l->L->Name + (l->Group == 1 ? " (red)" : " (yellow)"));

    diffBusy.store(true);
    diffDone.store(0);
    diffTotal.store((int)jobs.size());
    showDiffInfo();
    setStatus(su::Format("Exporting %d diff images (%d \xC3\x97 %d px) \xE2\x80\xA6", (int)jobs.size(), Wd,
                         Hd + DiffHeaderH(Wd)));

    WaitIdle();  // the previous export thread has finished (diffBusy was false); reap it
    Host* h = host;
    exportThread = std::thread([this, h, jobs, v, out, meta]() {
        std::vector<DiffResult> results;
        std::string fatalErr;
        try {
            results = renderDiffJobs(jobs, v, out, [this, h]() {
                diffDone.fetch_add(1);
                h->Invalidate();
            });
            fatalErr = writeReports(out, results, meta);
        } catch (const std::exception& e) {
            fatalErr = e.what();
        } catch (...) {
            fatalErr = "unknown error";
        }
        int nerr = 0;
        for (auto& r : results)
            if (!r.err.empty()) nerr++;
        int nres = (int)results.size();
        h->Post([this, h, fatalErr, nerr, nres, out]() {
            diffBusy.store(false);
            if (!fatalErr.empty()) h->Message("Diff export failed", fatalErr);
            else if (nerr > 0)
                h->Message("Diff export", su::Format("%d of %d images could not be written. See report.html in\n",
                                                     nerr, nres) +
                                              out);
            setStatus(su::Format("Diff export done: %d images in ", nres - nerr) + out);
            lastDiffDir = out;
            if (infoMode == "diff") showDiffInfo();
            if (fatalErr.empty() && diffOpenAfter) h->ShowFolder(out);
        });
    });
}

// The folder diff results are saved into: the fixed folder from Settings
// (created if needed), or a folder picked now.
std::string App::diffOutputFolder() {
    syncFromDisk();
    if (diffAskFolder) return host->OpenFolder("Choose where to save the diff images (a new sub-folder is created)");
    std::string dir = diffOutDir.empty() ? DefaultDiffDir() : diffOutDir;
    if (!fio::MkdirAll(dir)) {
        host->Message(std::string(AppName) + " \xE2\x80\x93 Diff",
                      "The diff output folder can't be used:\n" + dir +
                          "\n\nChoose another one in Settings \xE2\x80\xBA Diff Output Folder.");
        return "";
    }
    return dir;
}

std::string DefaultDiffDir() {
    std::string home = fio::HomeDir();
    if (home.empty()) return su::PathJoin(fio::TempDir(), "GerberView Diff");
    return su::PathJoin(su::PathJoin(home, "Documents"), "GerberView Diff");
}

std::string App::effectiveDiffDir() { return diffOutDir.empty() ? DefaultDiffDir() : diffOutDir; }

}  // namespace app
