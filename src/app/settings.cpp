// settings.json persistence (same file and format as the Go version):
// %AppData%\GerberView\settings.json on Windows, ~/.config/GerberView elsewhere.
#include "../util/fileio.h"
#include "../util/json.h"
#include "../util/strutil.h"
#include "app.h"

namespace app {

std::string SettingsPath() {
    std::string dir = fio::UserConfigDir();
    if (dir.empty()) return "";
    return su::PathJoin(su::PathJoin(dir, AppName), "settings.json");
}

// Reads the settings file. Fields missing from the file keep their zero values (like Go's json.Unmarshal).
bool ReadSettingsFile(Settings& s) {
    s = Settings();
    std::string p = SettingsPath();
    if (p.empty()) return false;
    std::string d;
    if (!fio::ReadFile(p, d)) return false;
    json::Value v;
    if (!json::Parse(d, v) || v.type != json::Value::Object) return false;
    auto str = [&](const char* k, std::string& out) {
        if (auto x = v.Get(k))
            if (x->type == json::Value::String) out = x->str;
    };
    auto num = [&](const char* k, double& out) {
        if (auto x = v.Get(k))
            if (x->type == json::Value::Number) out = x->num;
    };
    auto boolean = [&](const char* k, bool& out) {
        if (auto x = v.Get(k))
            if (x->type == json::Value::Bool) out = x->b;
    };
    double bg = 0, res = 0;
    str("units", s.Units);
    num("background", bg);
    num("panel_width", s.PanelW);
    boolean("snap", s.Snap);
    boolean("show_origin", s.ShowOrigin);
    num("diff_resolution", res);
    str("diff_output_folder", s.DiffOutDir);
    boolean("diff_ask_folder", s.DiffAsk);
    boolean("diff_dont_open_folder", s.DiffNoOpen);
    s.Background = (int)bg;
    s.DiffRes = (int)res;
    if (auto m = v.Get("layer_name_map"))
        if (m->type == json::Value::Object)
            for (auto& kv : m->obj)
                if (kv.second.type == json::Value::String) s.LayerNameMap[kv.first] = kv.second.str;
    return true;
}

static std::string toJSON(const Settings& s) {
    std::string o = "{\n";
    o += "  \"units\": " + json::Quote(s.Units) + ",\n";
    o += "  \"background\": " + std::to_string(s.Background) + ",\n";
    o += "  \"panel_width\": " + su::FmtG(s.PanelW) + ",\n";
    o += std::string("  \"snap\": ") + (s.Snap ? "true" : "false") + ",\n";
    o += std::string("  \"show_origin\": ") + (s.ShowOrigin ? "true" : "false") + ",\n";
    o += "  \"diff_resolution\": " + std::to_string(s.DiffRes) + ",\n";
    o += "  \"diff_output_folder\": " + json::Quote(s.DiffOutDir) + ",\n";
    o += std::string("  \"diff_ask_folder\": ") + (s.DiffAsk ? "true" : "false") + ",\n";
    o += std::string("  \"diff_dont_open_folder\": ") + (s.DiffNoOpen ? "true" : "false");
    if (!s.LayerNameMap.empty()) {
        o += ",\n  \"layer_name_map\": {";
        bool first = true;
        for (auto& kv : s.LayerNameMap) {
            o += (first ? "\n" : ",\n") + std::string("    ") + json::Quote(kv.first) + ": " + json::Quote(kv.second);
            first = false;
        }
        o += "\n  }";
    }
    o += "\n}";
    return o;
}

// This window's settings.
Settings App::current() const {
    Settings s;
    s.Units = units;
    s.Background = bgIndex;
    s.PanelW = panelW / scale;
    s.Snap = snap;
    s.ShowOrigin = showOrigin;
    s.DiffRes = diffRes;
    s.DiffOutDir = diffOutDir;
    s.DiffAsk = diffAskFolder;
    s.DiffNoOpen = !diffOpenAfter;
    return s;
}

void App::loadSettings() {
    Settings s;
    if (ReadSettingsFile(s)) {
        if (s.Units == "mm" || s.Units == "inch") units = s.Units;
        if (s.Background >= 0 && s.Background < 3) bgIndex = s.Background;
        if (s.PanelW > 100) panelW = int(s.PanelW);
        snap = s.Snap;
        showOrigin = s.ShowOrigin;
        if (s.DiffRes >= 1000 && s.DiffRes <= 20000) diffRes = s.DiffRes;
        diffOutDir = s.DiffOutDir;
        diffAskFolder = s.DiffAsk;
        diffOpenAfter = !s.DiffNoOpen;
        extraLayerMap = s.LayerNameMap;
    }
    // remember what we started with, so saving only writes what this window changed
    loadedSettings = current();
    if (loadedSettings.PanelW == 0) loadedSettings.PanelW = 290;
}

// Merges this window's changes into the settings file. Values this window did
// not change are taken from the file as it is now, so a second GerberView
// window closing later can't undo a change made here.
void App::saveSettings() {
    std::string p = SettingsPath();
    if (p.empty()) return;
    Settings cur = current(), base = loadedSettings, disk;
    if (!ReadSettingsFile(disk)) disk = cur;
    if (cur.Units != base.Units) disk.Units = cur.Units;
    if (cur.Background != base.Background) disk.Background = cur.Background;
    if (int(cur.PanelW) != int(base.PanelW)) disk.PanelW = cur.PanelW;
    if (cur.Snap != base.Snap) disk.Snap = cur.Snap;
    if (cur.ShowOrigin != base.ShowOrigin) disk.ShowOrigin = cur.ShowOrigin;
    if (cur.DiffRes != base.DiffRes) disk.DiffRes = cur.DiffRes;
    if (cur.DiffOutDir != base.DiffOutDir) disk.DiffOutDir = cur.DiffOutDir;
    if (cur.DiffAsk != base.DiffAsk) disk.DiffAsk = cur.DiffAsk;
    if (cur.DiffNoOpen != base.DiffNoOpen) disk.DiffNoOpen = cur.DiffNoOpen;
    std::string d = toJSON(disk);
    fio::MkdirAll(su::DirName(p));
    std::string tmp = p + ".tmp";
    if (fio::WriteFile(tmp, d)) {
        if (!fio::Rename(tmp, p)) {
            fio::WriteFile(p, d);
            fio::Remove(tmp);
        }
    }
    // what is on disk now is our new baseline
    loadedSettings = cur;
}

// Adopts diff settings that another GerberView window saved, unless this window changed them itself.
void App::syncFromDisk() {
    Settings disk;
    if (!ReadSettingsFile(disk)) return;
    Settings cur = current(), base = loadedSettings;
    if (cur.DiffOutDir == base.DiffOutDir && disk.DiffOutDir != cur.DiffOutDir) {
        diffOutDir = disk.DiffOutDir;
        loadedSettings.DiffOutDir = disk.DiffOutDir;
    }
    if (cur.DiffAsk == base.DiffAsk && disk.DiffAsk != cur.DiffAsk) {
        diffAskFolder = disk.DiffAsk;
        loadedSettings.DiffAsk = disk.DiffAsk;
    }
    if (cur.DiffNoOpen == base.DiffNoOpen && disk.DiffNoOpen != cur.DiffNoOpen) {
        diffOpenAfter = !disk.DiffNoOpen;
        loadedSettings.DiffNoOpen = disk.DiffNoOpen;
    }
    if (cur.DiffRes == base.DiffRes && disk.DiffRes != cur.DiffRes && disk.DiffRes >= 1000 && disk.DiffRes <= 20000) {
        diffRes = disk.DiffRes;
        loadedSettings.DiffRes = disk.DiffRes;
    }
}

// Called by the host when the window closes.
void App::Close() { saveSettings(); }

}  // namespace app
