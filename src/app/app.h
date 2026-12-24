// GerberView user interface, independent of the windowing system.
// A thin host (Win32, see src/win) feeds it input and blits its frame buffer.
//
// File map (one .cpp per area, mirroring the original Go package):
//   app.cpp         layout, view, painting of the canvas and overlays
//   panels.cpp      toolbar, layer list, info panel, status bar
//   commands.cpp    menus and command dispatch
//   events.cpp      mouse / keyboard handling
//   hit.cpp         hit testing, query, snapping, Align tool, info views
//   load.cpp        opening files / folders / zips, reload, colours
//   diff.cpp        diff mode: groups, pairs, colours, info
//   pairing.cpp     automatic layer pairing (overlap score + name table)
//   layermap.cpp    short-name -> artwork-name table
//   designlabel.cpp VPC number detection for legends / file names
//   diffexport.cpp  rendering the diff images and reports
//   settings.cpp    settings.json persistence
#pragma once
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../gerber/layer.h"
#include "../render/render.h"
#include "text.h"

namespace app {

using gerber::BBox;
using gerber::Pt;

extern const char* const AppName;
extern const char* const Version;

enum class Cursor { Arrow, Cross, Hand, Move, SizeWE, Wait };
enum class Button { Left, Middle, Right };
using Mods = int;
constexpr Mods ModShift = 1, ModCtrl = 2, ModAlt = 4;

// A menu entry; a non-empty Sub makes it a submenu.
struct MenuItem {
    std::string Label;
    int ID = 0;
    bool Checked = false;
    bool Disabled = false;
    bool Sep = false;
    std::vector<MenuItem> Sub;
    bool HasSub = false;  // true for submenus (even when Sub is empty)
    static MenuItem Item(const std::string& label, int id, bool checked = false, bool disabled = false) {
        MenuItem m;
        m.Label = label;
        m.ID = id;
        m.Checked = checked;
        m.Disabled = disabled;
        return m;
    }
    static MenuItem Separator() {
        MenuItem m;
        m.Sep = true;
        return m;
    }
    static MenuItem Submenu(const std::string& label, std::vector<MenuItem> sub, bool disabled = false) {
        MenuItem m;
        m.Label = label;
        m.Sub = std::move(sub);
        m.HasSub = true;
        m.Disabled = disabled;
        return m;
    }
};

// Implemented by the platform layer.
class Host {
public:
    virtual ~Host() = default;
    virtual void Invalidate() = 0;
    virtual void SetTitle(const std::string& s) = 0;
    virtual void SetCursor(Cursor c) = 0;
    virtual std::vector<std::string> OpenFiles() = 0;
    virtual std::string OpenFolder(const std::string& title) = 0;
    virtual std::string SaveFile(const std::string& title, const std::string& defName, const std::string& filterName,
                                 const std::string& pattern) = 0;
    virtual bool PickColor(RGBA in, RGBA& out) = 0;
    virtual int Popup(const std::vector<MenuItem>& items, int x, int y) = 0;
    virtual void Message(const std::string& title, const std::string& text) = 0;
    virtual void SetClipboard(const std::string& text) = 0;
    virtual void Quit() = 0;
    // Runs f on the UI thread (safe to call from any thread).
    virtual void Post(std::function<void()> f) = 0;
    // Opens a folder in the file manager.
    virtual void ShowFolder(const std::string& path) = 0;
    // OK / Cancel message; true = OK.
    virtual bool Confirm(const std::string& title, const std::string& text) = 0;
};

enum class Tool { Pan, Zoom, Measure, Query, Align, Diff };

struct CovKey {
    render::View v;
    bool outline = false;
    int gen = -1;
    bool operator==(const CovKey& o) const;
    bool operator!=(const CovKey& o) const { return !(*this == o); }
};

// A loaded layer with its display state.
struct Layer {
    gerber::LayerP L;
    gerber::Class Class;
    std::string Path;  // file path, or "archive.zip|entry"
    RGBA Color;
    double Opacity = 1;
    bool Visible = true;
    std::shared_ptr<gerber::DrillFormat> Override;
    Pt Offset;      // alignment shift applied when displaying (mm)
    bool Sel = false;  // multi-selection in the layer list
    int Group = 0;  // diff group: 0 none, 1 red, 2 yellow
    int gen = 0;
    int batch = 0;
    int sub = 0;  // design block within a batch (two designs in one folder)

    RGBA savedColor;
    double savedOpacity = 1;
    bool diffSaved = false;

    std::vector<uint8_t> cov;
    CovKey covKey;
    bool hasCov = false;
};
using LayerP = std::shared_ptr<Layer>;
using Layers = std::vector<LayerP>;
using LayerFilter = std::function<bool(const Layer*)>;

struct InfoLine {
    std::string K, V;
    bool Head = false;
    bool Warn = false;
    InfoLine(std::string k = "", std::string v = "", bool head = false, bool warn = false)
        : K(std::move(k)), V(std::move(v)), Head(head), Warn(warn) {}
};

struct HitRef {
    LayerP layer;
    gerber::LayerP data;  // keeps the parsed data (and prim) alive
    const gerber::Prim* prim = nullptr;
    double area = 0;
};

struct DiffPair {
    LayerP Red, Yellow;
    double Score = 0;  // geometric overlap 0..1
    bool NameMatch = false;
    bool Manual = false;
};

struct SavedLook {
    bool visible;
    RGBA color;
    double opacity;
};

// Persistent settings (settings.json).
struct Settings {
    std::string Units;
    int Background = 0;
    double PanelW = 0;  // unscaled pixels
    bool Snap = false;
    bool ShowOrigin = false;
    int DiffRes = 0;
    std::string DiffOutDir;
    bool DiffAsk = false;
    bool DiffNoOpen = false;
    std::map<std::string, std::string> LayerNameMap;  // extra short-name -> artwork codes
};
std::string SettingsPath();
bool ReadSettingsFile(Settings& s);

enum class DragKind { None, Pan, ZoomBox, Splitter, Layer, Pending, DiffBox };

// The whole viewer state.
class App {
public:
    explicit App(Host* h);
    ~App();

    // ---- host API ----
    void SetScale(double s);
    void Resize(int w, int h);
    Image* Paint();
    Image* Frame() { return &fb; }
    std::vector<MenuItem> MenuBar();
    void Command(int id);
    void MouseDown(int x, int y, Button b, Mods m);
    void MouseUp(int x, int y, Button b, Mods m);
    void MouseMove(int x, int y, Mods m);
    void MouseLeave();
    void Wheel(int x, int y, double notches, Mods m);
    bool KeyDown(int key, Mods m);
    void OpenPaths(const std::vector<std::string>& paths);
    bool Busy() const { return diffBusy.load(); }
    void Close();
    // Waits for background diff exports (used by tests / shutdown).
    void WaitIdle();

    // ---- state (public for tests and the host; treat as internal) ----
    Host* host;
    double scale = 1;
    std::shared_ptr<Fonts> fonts;
    int W = 0, H = 0;
    Image fb;

    Layers layers;
    int active = -1;
    int genCtr = 0;

    // view
    double cx = 0, cy = 0, ppm = 10;
    bool mirror = false;
    int rot = 0;
    bool hasView = false;

    Tool tool = Tool::Pan;
    std::string units = "mm";
    bool outline = false;
    bool transparent = false;
    bool snap = true;
    bool showOrigin = true;
    int bgIndex = 0;

    // interaction
    int mx = 0, my = 0;
    bool mouseIn = false;
    DragKind drag = DragKind::None;
    Button dragBtn = Button::Left;
    int pressX = 0, pressY = 0;
    int lastX = 0, lastY = 0;
    int dragLayerIdx = 0;
    int dropIdx = 0;
    std::chrono::steady_clock::time_point lastClickT;
    int lastClickX = 0, lastClickY = 0;

    bool measuring = false;  // first point set, following mouse
    Pt measA, measB;
    bool hasMeasure = false;
    bool hasSnap = false;
    Pt snapPt;
    std::string snapDesc;

    int alignStage = 0;  // 0: pick point on moving layers, 1: pick reference point
    Pt alignFrom;
    Layers alignMove;
    std::vector<std::map<Layer*, Pt>> alignUndo;
    Layer* snapLayer = nullptr;
    const gerber::Prim* snapPrim = nullptr;
    bool alignSavedOn = false;
    std::map<Layer*, SavedLook> alignSaved;  // looks before drill-align mode
    LayerP alignDrillMove, alignDrillRef;
    double alignFromW = 0, alignFromH = 0;  // size of the pad picked in step 1 (mm)
    bool lastNudge = false;

    std::vector<DiffPair> pairs;
    bool diffMode = false;
    std::string diffHow;
    int diffCur = -1;
    int diffRes = 4000;
    bool hasDiffWin = false;
    Pt diffWin[2];
    std::atomic<bool> diffBusy{false};
    std::atomic<int> diffDone{0};
    std::atomic<int> diffTotal{0};
    std::string lastDiffDir;
    bool diffPicking = false;  // dragging the overlap-check area
    std::string diffOutDir;    // fixed output folder ("" = Documents\GerberView Diff)
    bool diffAskFolder = false;
    bool diffOpenAfter = true;
    Settings loadedSettings;
    std::map<std::string, std::string> extraLayerMap;
    BBox pairRegion;
    std::string pairRegionDesc;
    int batchCtr = 0;
    int lastClickRow = 0;

    std::vector<HitRef> hits;
    int hitIdx = 0;
    Pt hitAt;
    bool hasSelected = false;
    HitRef selected;
    std::vector<uint8_t> hlMask;
    CovKey hlKey;
    const gerber::Prim* hlPrim = nullptr;
    gerber::LayerP hlData;

    std::vector<InfoLine> info;
    std::string infoTitle;
    std::string infoMode;
    int infoTop = 0;
    int listTop = 0;

    int panelW = 0;
    int hoverBtn = -1;
    std::string status;
    std::chrono::steady_clock::time_point statusAt;

    Image board;
    bool hasBoard = false;
    std::string boardKey;
    double lastRenderMs = 0;
    int panShiftX = 0, panShiftY = 0;  // shift applied to the cached board while fast-panning

    render::Raster raster;
    std::vector<uint8_t> ovBuf;
    std::thread exportThread;  // background diff export (joined before the next one / on exit)

    // ---- app.cpp: layout / view / painting ----
    int px(double v) const;
    void invalidate();
    int toolbarH() const { return px(38); }
    int statusH() const { return px(24); }
    int splitW() const { return px(5); }
    void clampPanel();
    Rect panelRect();
    Rect splitterRect();
    Rect canvasRect();
    int headerH() const { return px(26); }
    int rowH() const { return px(26); }
    Rect listRect();
    Rect infoHeaderRect();
    Rect infoRect();
    int visibleRows();
    render::View view();
    Pt toWorld(int x, int y);
    void toWin(Pt p, double& x, double& y);
    BBox contentBox(bool visibleOnly);
    void fitBox(const BBox& b);
    void clampZoom();
    void zoomAt(int x, int y, double f);
    void panBy(int dx, int dy);
    std::string fmtLen(double mm) const;
    std::string fmtSize(double mm) const;
    std::string fmtXY(Pt p) const;
    void setStatus(const std::string& s);
    RGBA bg() const;
    double effOpacity(const Layer& l) const;
    Layers drawOrder();
    std::string boardSignature(const render::View& v);
    void renderBoard(const render::View& v);
    void paintCanvas();
    void paintEmptyHint(Rect c);
    void paintHighlight(Rect c, render::View v);
    void ovDraw(Rect clip, double x0, double y0, double x1, double y1, RGBA col,
                const std::function<void(render::Raster&)>& fn);
    void aaLine(Rect clip, double x0, double y0, double x1, double y1, double w, RGBA col);
    void aaRing(Rect clip, double cx, double cy, double rad, double w, RGBA col);
    void aaDisc(Rect clip, double cx, double cy, double rad, RGBA col);
    void label(Rect clip, int x, int y, const std::string& s, RGBA fg, RGBA bgc);
    void paintOverlays(Rect c, const render::View& v);
    void paintScaleBar(Rect c);

    // ---- panels.cpp ----
    struct TbButton {
        std::string label;
        int cmd = 0;
        std::string tip;
        std::function<bool(const App&)> on;
        bool sep = false;
    };
    std::vector<TbButton> toolbarButtons() const;
    std::vector<Rect> toolbarLayout();
    void paintToolbar();
    void paintPanel();
    void paintHeader(Rect r, const std::string& s);
    void paintScrollbar(Rect r, int top, int vis, int total);
    void rowParts(Rect r, Rect& cb, Rect& sw);
    int rowAt(int x, int y);
    void paintStatus();

    // ---- commands.cpp ----
    LayerP activeLayer();
    std::vector<MenuItem> drillMenu(const LayerP& l);
    std::vector<MenuItem> opacityMenu(const LayerP& l);
    std::vector<MenuItem> layerPopup(int idx);
    std::vector<MenuItem> canvasPopup();
    void showHelp();
    void setTool(Tool t);
    void drillCommand(const LayerP& l, int id);
    void moveLayer(int from, int to);
    void ensureRowVisible(int i);
    void removeLayer(int i);
    void exportPNG();
    void copyInfo();
    void sortLayers();
    void showSettings();

    // ---- events.cpp ----
    void updateCursor();
    void afterSelChange();

    // ---- hit.cpp ----
    void query(int x, int y);
    void selectHit();
    void clearSelection();
    Pt measurePoint(int x, int y, Mods m);
    Pt snapPoint(int x, int y, Mods m, const LayerFilter& filter);
    Pt snapMatching(int x, int y, Mods m, const LayerFilter& filter);
    Pt snapVertices(Pt p, const LayerFilter& filter);
    Layers movingLayers();
    void startAlign();
    void alignRestore();
    LayerFilter alignFilter(int stage);
    void alignClick(int x, int y, Mods m);
    void shiftLayers(const Layers& ls, Pt d);
    void undoAlign();
    void resetOffsets(const Layers& ls);
    void nudge(int dx, int dy);
    void showAlignInfo(const Pt* last);
    void refreshInfo();
    void showInfoDefault();
    void showMeasureInfo();
    void showLayerInfo(const LayerP& l);
    void showApertures(const LayerP& l);
    std::string convDesc(const std::string& d) const;
    void showPrimInfo();
    void segInfo(std::vector<InfoLine>& lines, const std::vector<gerber::Seg>& segs, Pt off);
    std::string fmtArea(double mm2) const;

    // ---- load.cpp ----
    struct Source {
        std::string path;  // display / reload path ("archive.zip|entry" for zips)
        std::string name;
        std::string data;
        std::shared_ptr<gerber::NCParam> ncparam;
    };
    int addSources(std::vector<Source>& srcs, std::vector<std::string>& skipped);
    void reloadAll();
    void reloadLayers(const Layers& ls);
    void updateTitle();
    void assignColor(Layer& l);

    // ---- diff.cpp ----
    bool detectGroups(Layers& red, Layers& yellow, std::string& how);
    void sortPairs();
    void applyDiffColors();
    void exitDiff();
    void swapDiffGroups();
    void stepPair(int d);
    void setGroup(int g);
    void pairWith(const LayerP& other);
    void unpair();
    std::vector<MenuItem> partnerMenu(const LayerP& l);
    LayerP partner(const LayerP& l);
    std::string shortName(const LayerP& l);
    void showDiffInfo();

    // ---- pairing.cpp ----
    void startDiff(bool autoPair);
    void askExportArea();
    void regionPicked(Pt w0, Pt w1);
    Layers groupLayers(int g);
    void runPairing(const BBox& region, const std::string& desc);
    BBox checkRegion(const Layers& red, const Layers& yellow);
    std::vector<std::vector<double>> pairScores(const Layers& red, const Layers& yellow, const BBox& region);
    std::vector<DiffPair> autoPair(const Layers& red, const Layers& yellow, const BBox& region);

    // ---- layermap.cpp ----
    std::map<std::string, std::vector<std::string>> layerMap();
    void showLayerMap();

    // ---- designlabel.cpp ----
    void designLabels(std::string& red, std::string& yellow);

    // ---- diffexport.cpp ----
    void exportDiffWindow(Rect r);
    std::string diffOutputFolder();
    std::string effectiveDiffDir();

    // ---- settings.cpp ----
    Settings current() const;
    void loadSettings();
    void saveSettings();
    void syncFromDisk();
};

// ---- free helpers shared between the source files (and the tests) ----
render::View LayerView(render::View v, const Layer& l);
RGBA Mix(RGBA a, RGBA b, double t);
void SortBlock(Layers& ls);
std::string ElidePath(const std::string& p, int n);
std::string LayerNames(const Layers& ls);
bool IsDrillLayer(const Layer& l);
LayerP PickDrill(const Layers& ls);
Pt PrimCenter(const gerber::Prim& pr, Pt nearPt);
Pt PolyCentroid(const std::vector<Pt>& pts);
bool ShapeHit(const gerber::Shape& s, Pt p, double tol);
std::string Stem(const Layer& l);
bool PrefixSplit(const Layers& ls, Layers& in, Layers& out, std::string& prefix);
std::string CommonPrefix(const Layers& ls);
void OrderGroups(const Layers& g1, const Layers& g2, Layers& red, Layers& yellow);
std::vector<std::string> NameParts(const std::string& name, const std::string& prefix);
std::vector<int> HungarianMax(const std::vector<std::vector<double>>& w);
double NameHint(const std::vector<std::string>& pa, const std::vector<std::string>& pb);
std::set<std::string> ShortOnlyKeys(const std::map<std::string, std::vector<std::string>>& m);
bool ShortStyle(const Layers& ls, const std::string& prefix, const std::set<std::string>& keys);
bool TableMatch(const std::map<std::string, std::vector<std::string>>& m, const std::vector<std::string>& shortN,
                const std::vector<std::string>& longN, bool longIsDrill);
bool ListedIn(const std::map<std::string, std::vector<std::string>>& m, const std::vector<std::string>& shortN);
std::vector<std::string> VpcIn(const std::string& s);
std::string MajorityVPC(const Layers& ls);
std::string CommonPrefixCase(const Layers& ls);
std::string SafeName(std::string s);
std::string DefaultDiffDir();
int DiffHeaderH(int w);
bool IsAnySel(const Layers& ls);

// Command IDs (menus / toolbar).
enum Cmd {
    cmdOpen = 100,
    cmdOpenFolder,
    cmdReload,
    cmdCloseLayer,
    cmdCloseAll,
    cmdExportPNG,
    cmdCopyInfo,
    cmdExit,

    cmdFit,
    cmdFitLayer,
    cmdZoomIn,
    cmdZoomOut,
    cmdMirror,
    cmdRotate,
    cmdOutline,
    cmdTransparent,
    cmdOrigin,
    cmdUnits,
    cmdUnitsMM,
    cmdUnitsInch,
    cmdBg0,
    cmdBg1,
    cmdBg2,

    cmdToolPan,
    cmdToolZoom,
    cmdToolMeasure,
    cmdToolQuery,
    cmdSnap,
    cmdClearMeasure,

    cmdShowAll,
    cmdHideAll,
    cmdSolo,
    cmdLayerUp,
    cmdLayerDown,
    cmdLayerColor,
    cmdLayerInfo,
    cmdApertures,
    cmdSortLayers,
    cmdReloadLayer,
    cmdCopyCoord,

    cmdHelpKeys,
    cmdAbout,

    cmdToolAlign,
    cmdUndoAlign,
    cmdResetOffset,
    cmdResetAllOffsets,

    cmdDiff,
    cmdDiffExit,
    cmdDiffSwap,
    cmdDiffNext,
    cmdDiffPrev,
    cmdDiffShowAll,
    cmdDiffWhole,
    cmdDiffRed,
    cmdDiffYellow,
    cmdDiffUnpair,
    cmdDiffOpenLast,
    cmdDiffRes2k,
    cmdDiffRes4k,
    cmdDiffRes8k,
    cmdDiffRes12k,
    cmdDiffExportTool,
    cmdDiffAuto,
    cmdSetOutDir,
    cmdOpenOutDir,
    cmdResetOutDir,
    cmdToggleAskDir,
    cmdToggleOpenAfter,
    cmdShowSettings,
    cmdOutDirInfo,
    cmdShowLayerMap,
};
constexpr int cmdPairBase = 1000;  // + layer index
constexpr int cmdOpacityBase = 400;  // + percent/10
constexpr int cmdDrillBase = 500;
constexpr int cmdDrillAuto = cmdDrillBase;
constexpr int cmdDrillLeading = cmdDrillBase + 1;
constexpr int cmdDrillTrailing = cmdDrillBase + 2;
constexpr int cmdDrillFmt0 = cmdDrillBase + 10;

// Virtual key codes (Windows VK_* values).
enum Key {
    KeyEscape = 27,
    KeySpace = 32,
    KeyPgUp = 33,
    KeyPgDn = 34,
    KeyHome = 36,
    KeyArrowLeft = 37,
    KeyArrowUp = 38,
    KeyArrowRight = 39,
    KeyArrowDown = 40,
    KeyDelete = 46,
    KeyF1 = 112,
    KeyF5 = 116,
    KeyAdd = 107,
    KeySubtract = 109,
    KeyOemPlus = 187,
    KeyOemMinus = 189,
    KeyOemComma = 188,
};

// Theme colours.
extern const RGBA colPanel, colToolbar, colBorder, colText, colDim, colAccent, colHover, colActive, colPressed,
    colWarn, colMeasure, colSnap, colHilite;
struct BgColor {
    const char* name;
    RGBA c;
};
extern const BgColor bgColors[3];

// Diff colours.
extern const RGBA diffRed, diffYellow;
constexpr double diffYellowOpacity = 0.40;

}  // namespace app
