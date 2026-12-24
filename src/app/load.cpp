// Opening files / folders / zips, reloading, and layer colours.
#include <algorithm>
#include <set>
#include <thread>

#include "../util/fileio.h"
#include "../util/strutil.h"
#include "../util/zip.h"
#include "app.h"

namespace app {

namespace {

const std::set<std::string> skipExt = {
    ".pdf",  ".png", ".jpg", ".jpeg", ".bmp", ".gif",  ".zip", ".doc", ".docx", ".xls",       ".xlsx",
    ".csv",  ".htm", ".html", ".exe", ".dll", ".brd",  ".kicad_pcb", ".pcbdoc", ".step", ".stp", ".ipc",
    ".dxf",  ".dwg", ".svg", ".7z",  ".rar", ".log",  ".json",
};

const uint64_t maxFileSize = 400ull << 20;

bool eqFold(const std::string& a, const std::string& b) { return su::ToLower(a) == su::ToLower(b); }

std::shared_ptr<gerber::NCParam> findNCParam(const std::string& dir) {
    for (const char* n : {"nc_param.txt", "NC_PARAM.TXT", "Nc_param.txt"}) {
        std::string d;
        if (fio::ReadFile(su::PathJoin(dir, n), d)) return gerber::ParseNCParam(d);
    }
    return nullptr;
}

void readDir(const std::string& dir, std::vector<App::Source>& out, std::vector<std::string>& skipped) {
    auto nc = findNCParam(dir);
    for (auto& p : fio::ReadDir(dir)) {
        if (fio::IsDir(p)) continue;
        std::string n = su::BaseName(p);
        std::string ext = su::ToLower(su::Ext(n));
        if (skipExt.count(ext) || su::HasPrefix(n, ".") || eqFold(n, "nc_param.txt") || eqFold(n, "art_param.txt"))
            continue;
        std::error_code ec;
        auto size = std::filesystem::file_size(fio::P(p), ec);
        if (ec || size > maxFileSize || size == 0) continue;
        std::string data;
        if (!fio::ReadFile(p, data)) continue;
        if (gerber::Sniff(data) == gerber::FileKind::Unknown) {
            skipped.push_back(n);
            continue;
        }
        out.push_back({p, n, std::move(data), nc});
    }
}

bool readZip(const std::string& path, std::vector<App::Source>& out, std::vector<std::string>& skipped,
             std::string& err) {
    zipr::Reader zr;
    if (!zr.Open(path, err)) return false;
    std::shared_ptr<gerber::NCParam> nc;
    for (auto& f : zr.Entries()) {
        if (eqFold(su::BaseName(f.name), "nc_param.txt")) {
            std::string d, e;
            if (zr.Read(f, d, e, maxFileSize)) nc = gerber::ParseNCParam(d);
        }
    }
    for (auto& f : zr.Entries()) {
        if (f.isDir() || f.size > maxFileSize) continue;
        std::string base = su::BaseName(f.name);
        if (skipExt.count(su::ToLower(su::Ext(base))) || su::HasPrefix(base, ".") || su::HasPrefix(f.name, "__MACOSX") ||
            eqFold(base, "nc_param.txt") || eqFold(base, "art_param.txt"))
            continue;
        std::string d, e;
        if (!zr.Read(f, d, e, maxFileSize)) continue;
        if (gerber::Sniff(d) == gerber::FileKind::Unknown) {
            skipped.push_back(base);
            continue;
        }
        out.push_back({path + "|" + f.name, base, std::move(d), nc});
    }
    return true;
}

gerber::LayerP parseSource(const App::Source& s, const std::shared_ptr<gerber::DrillFormat>& override) {
    switch (gerber::Sniff(s.data)) {
        case gerber::FileKind::Gerber: return gerber::ParseGerber(s.data, s.name);
        case gerber::FileKind::Drill: {
            gerber::DrillOptions o;
            o.Override = override;
            o.NC = s.ncparam;
            return gerber::ParseExcellon(s.data, s.name, o);
        }
        default: return nullptr;
    }
}

bool loadSource(const std::string& path, App::Source& out, std::string& err) {
    size_t i = path.find('|');
    if (i != std::string::npos && i > 0) {
        std::string zp = path.substr(0, i), entry = path.substr(i + 1);
        zipr::Reader zr;
        if (!zr.Open(zp, err)) {
            err = su::BaseName(zp) + ": " + err;
            return false;
        }
        std::shared_ptr<gerber::NCParam> nc;
        const zipr::Entry* found = nullptr;
        for (auto& f : zr.Entries()) {
            if (f.name == entry) found = &f;
            if (eqFold(su::BaseName(f.name), "nc_param.txt")) {
                std::string d, e;
                if (zr.Read(f, d, e, maxFileSize)) nc = gerber::ParseNCParam(d);
            }
        }
        if (!found) {
            err = entry + " not found in " + su::BaseName(zp);
            return false;
        }
        std::string d;
        if (!zr.Read(*found, d, err, maxFileSize)) return false;
        out = {path, su::BaseName(entry), std::move(d), nc};
        return true;
    }
    std::string d;
    if (!fio::ReadFile(path, d)) {
        err = "open " + path + ": cannot read the file";
        return false;
    }
    out = {path, su::BaseName(path), std::move(d), findNCParam(su::DirName(path))};
    return true;
}

}  // namespace

// Loads files, folders and zip archives.
void App::OpenPaths(const std::vector<std::string>& paths) {
    host->SetCursor(Cursor::Wait);
    std::vector<Source> srcs;
    std::vector<std::string> skipped, errs;
    for (auto& p : paths) {
        if (!fio::Exists(p)) {
            errs.push_back(p + ": file not found");
            continue;
        }
        if (fio::IsDir(p)) {
            readDir(p, srcs, skipped);
        } else if (eqFold(su::Ext(p), ".zip")) {
            std::string err;
            if (!readZip(p, srcs, skipped, err)) errs.push_back(su::BaseName(p) + ": " + err);
        } else {
            std::error_code ec;
            auto size = std::filesystem::file_size(fio::P(p), ec);
            if (!ec && size > maxFileSize) {
                errs.push_back(su::BaseName(p) + ": file too large");
                continue;
            }
            std::string data;
            if (!fio::ReadFile(p, data)) {
                errs.push_back(p + ": cannot read the file");
                continue;
            }
            srcs.push_back({p, su::BaseName(p), std::move(data), findNCParam(su::DirName(p))});
        }
    }
    std::vector<std::string> sk;
    int added = addSources(srcs, sk);
    skipped.insert(skipped.end(), sk.begin(), sk.end());

    std::string msg = su::Format("Loaded %d layer(s)", added);
    if (!skipped.empty()) {
        std::vector<std::string> show = skipped;
        if (show.size() > 4) {
            show.resize(4);
            show.push_back("\xE2\x80\xA6");
        }
        msg += su::Format(" \xC2\xB7 skipped %d non-Gerber file(s): ", (int)skipped.size()) + su::Join(show, ", ");
    }
    setStatus(msg);
    if (!errs.empty()) host->Message("Some files could not be opened", su::Join(errs, "\n"));
    else if (added == 0 && srcs.size() + skipped.size() > 0)
        host->Message(AppName, "No Gerber or Excellon drill data was found in the selected files.");
    updateCursor();
}

int App::addSources(std::vector<Source>& srcs, std::vector<std::string>& skipped) {
    std::vector<gerber::LayerP> parsed(srcs.size());
    {
        std::atomic<size_t> next{0};
        auto worker = [&]() {
            for (;;) {
                size_t i = next.fetch_add(1);
                if (i >= srcs.size()) return;
                try {
                    parsed[i] = parseSource(srcs[i], nullptr);
                } catch (...) {
                    parsed[i] = nullptr;
                }
            }
        };
        int nw = std::max(1, std::min((int)std::thread::hardware_concurrency(), (int)srcs.size()));
        std::vector<std::thread> th;
        for (int i = 1; i < nw; i++) th.emplace_back(worker);
        worker();
        for (auto& t : th) t.join();
    }
    bool first = layers.empty();
    batchCtr++;
    int added = 0;
    Layers newOnes;
    for (size_t i = 0; i < parsed.size(); i++) {
        auto& gl = parsed[i];
        if (!gl) {
            skipped.push_back(srcs[i].name);
            continue;
        }
        // replace an already loaded copy of the same file
        bool replaced = false;
        for (auto& ex : layers) {
            if (ex->Path == srcs[i].path) {
                ex->L = gl;
                ex->Class = gerber::Classify(*gl);
                ex->gen = ++genCtr;
                replaced = true;
            }
        }
        if (replaced) {
            added++;
            continue;
        }
        auto l = std::make_shared<Layer>();
        l->L = gl;
        l->Class = gerber::Classify(*gl);
        l->Path = srcs[i].path;
        l->Visible = true;
        l->Opacity = 1;
        l->gen = ++genCtr;
        l->batch = batchCtr;
        newOnes.push_back(l);
        added++;
    }
    // If one folder / zip holds two designs (e.g. "cs, wc, l2..." and
    // "VPC..._Waived_CS.art ..."), keep each design together as its own block.
    if (newOnes.size() >= 4) {
        Layers g1, g2;
        std::string pfx;
        if (PrefixSplit(newOnes, g1, g2, pfx) && g1.size() >= 2 && g2.size() >= 2) {
            Layers firstG, secondG;
            OrderGroups(g1, g2, firstG, secondG);
            for (auto& l : firstG) l->sub = 0;
            for (auto& l : secondG) l->sub = 1;
        }
    }
    SortBlock(newOnes);
    // everything opened later goes below what is already loaded
    for (auto& l : newOnes) {
        assignColor(*l);  // sees the layers added before it, so colours stay distinct
        layers.push_back(l);
    }
    if (!layers.empty() && (active < 0 || active >= (int)layers.size())) active = 0;
    if (added > 0) {
        if (first || !hasView) fitBox(contentBox(false));
        clearSelection();
        showInfoDefault();
        updateTitle();
    }
    invalidate();
    return added;
}

void App::reloadAll() { reloadLayers(layers); }

void App::reloadLayers(const Layers& ls) {
    std::vector<std::string> errs;
    for (auto& l : ls) {
        Source s;
        std::string err;
        if (!loadSource(l->Path, s, err)) {
            errs.push_back(err);
            continue;
        }
        gerber::LayerP gl;
        try {
            gl = parseSource(s, l->Override);
        } catch (...) {
        }
        if (!gl) {
            errs.push_back(s.name + ": not a Gerber/drill file any more");
            continue;
        }
        l->L = gl;
        l->Class = gerber::Classify(*gl);
        l->gen = ++genCtr;
    }
    if (hasSelected) clearSelection();
    if (!errs.empty()) host->Message("Reload", su::Join(errs, "\n"));
    if (ls.size() > 1) setStatus(su::Format("Reloaded %d layer(s)", (int)(ls.size() - errs.size())));
    refreshInfo();
    invalidate();
}

void App::updateTitle() {
    if (layers.empty()) {
        host->SetTitle(std::string(AppName) + " " + Version);
        return;
    }
    std::string p = layers[0]->Path;
    size_t i = p.find('|');
    if (i != std::string::npos && i > 0) p = su::BaseName(p.substr(0, i));
    else p = su::BaseName(su::DirName(p));
    host->SetTitle(su::Format("%s %s \xE2\x80\x94 %s (%d layers)", AppName, Version, p.c_str(), (int)layers.size()));
}

namespace {
const RGBA innerPalette[] = {Rgb(46, 196, 110), Rgb(231, 170, 30), Rgb(170, 100, 245), Rgb(20, 190, 205),
                             Rgb(236, 92, 160), Rgb(150, 205, 60), Rgb(240, 120, 60), Rgb(110, 150, 255)};
const RGBA extraPalette[] = {Rgb(255, 120, 200), Rgb(120, 255, 220), Rgb(255, 200, 120), Rgb(180, 140, 255),
                             Rgb(140, 220, 255), Rgb(220, 255, 140), Rgb(255, 160, 160)};
const int nInner = 8, nExtra = 7;
uint32_t key(RGBA c) { return uint32_t(c.R) << 24 | uint32_t(c.G) << 16 | uint32_t(c.B) << 8 | c.A; }
}  // namespace

void App::assignColor(Layer& l) {
    std::set<uint32_t> used;
    for (auto& ex : layers) used.insert(key(ex->Color));
    auto isUsed = [&](RGBA c) { return used.count(key(c)) > 0; };
    RGBA c;
    double op = 1.0;
    switch (l.Class.Type) {
        case gerber::LayerType::TopCopper: c = Rgb(232, 72, 62); break;
        case gerber::LayerType::BottomCopper: c = Rgb(58, 128, 246); break;
        case gerber::LayerType::Inner: {
            int idx = l.Class.Inner;
            if (idx <= 0) idx = (int)used.size();
            c = innerPalette[idx % nInner];
            for (int k = 0; isUsed(c) && k < nInner; k++) {
                idx++;
                c = innerPalette[idx % nInner];
            }
            break;
        }
        case gerber::LayerType::TopMask:
            c = Rgb(186, 110, 255);
            op = 0.5;
            break;
        case gerber::LayerType::BottomMask:
            c = Rgb(90, 220, 200);
            op = 0.5;
            break;
        case gerber::LayerType::TopSilk: c = Rgb(245, 245, 245); break;
        case gerber::LayerType::BottomSilk: c = Rgb(250, 222, 90); break;
        case gerber::LayerType::TopPaste:
            c = Rgb(185, 185, 195);
            op = 0.7;
            break;
        case gerber::LayerType::BottomPaste:
            c = Rgb(140, 140, 155);
            op = 0.7;
            break;
        case gerber::LayerType::Outline: c = Rgb(255, 210, 0); break;
        case gerber::LayerType::Drill: c = Rgb(215, 225, 240); break;
        case gerber::LayerType::Mech: c = Rgb(160, 160, 170); break;
        default: c = extraPalette[0];
    }
    std::vector<RGBA> all(innerPalette, innerPalette + nInner);
    all.insert(all.end(), extraPalette, extraPalette + nExtra);
    for (RGBA x : {Rgb(232, 72, 62), Rgb(58, 128, 246), Rgb(250, 222, 90), Rgb(186, 110, 255), Rgb(90, 220, 200)})
        all.push_back(x);
    for (size_t k = 0; isUsed(c) && k < all.size(); k++) c = all[(k + layers.size()) % all.size()];
    l.Color = c;
    l.Opacity = op;
}

}  // namespace app
