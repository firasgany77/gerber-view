// Menus and command dispatch.
#include <algorithm>
#include <cmath>

#include "../util/fileio.h"
#include "../util/png.h"
#include "../util/strutil.h"
#include "app.h"

namespace app {

namespace {
struct DrillFmtEntry {
    const char* label;
    bool metric;
    int i, d;
};
const DrillFmtEntry drillFormats[] = {
    {"Inch 2:3", false, 2, 3},  {"Inch 2:4", false, 2, 4},  {"Inch 2:5", false, 2, 5},
    {"Inch 2:6", false, 2, 6},  {"Metric 3:2", true, 3, 2}, {"Metric 3:3", true, 3, 3},
    {"Metric 4:2", true, 4, 2}, {"Metric 4:3", true, 4, 3}, {"Metric 4:4", true, 4, 4},
};
const int nDrillFormats = sizeof(drillFormats) / sizeof(drillFormats[0]);
using MI = MenuItem;
}  // namespace

LayerP App::activeLayer() {
    if (active >= 0 && active < (int)layers.size()) return layers[active];
    return nullptr;
}

std::vector<MenuItem> App::drillMenu(const LayerP& l) {
    // always the same structure (the native menu bar is built once)
    bool isDrill = l && l->L->IsDrill;
    gerber::DrillFormat f;
    if (isDrill) f = l->L->DrillFmt;
    std::vector<MenuItem> items = {MI::Item("Automatic (from file)", cmdDrillAuto, isDrill && !l->Override, !isDrill),
                                   MI::Separator()};
    for (int i = 0; i < nDrillFormats; i++) {
        auto& df = drillFormats[i];
        items.push_back(MI::Item(df.label, cmdDrillFmt0 + i,
                                 isDrill && f.Metric == df.metric && f.Int == df.i && f.Dec == df.d, !isDrill));
    }
    items.push_back(MI::Separator());
    items.push_back(MI::Item("Leading zeros suppressed", cmdDrillLeading, isDrill && f.Zeros != 'T', !isDrill));
    items.push_back(MI::Item("Trailing zeros suppressed", cmdDrillTrailing, isDrill && f.Zeros == 'T', !isDrill));
    return items;
}

std::vector<MenuItem> App::opacityMenu(const LayerP& l) {
    std::vector<MenuItem> items;
    for (int p : {100, 80, 60, 40, 20})
        items.push_back(MI::Item(su::Format("%d %%", p), cmdOpacityBase + p / 10,
                                 l && int(l->Opacity * 100 + 0.5) == p, !l));
    return items;
}

// The main menu. Call again to refresh check states.
std::vector<MenuItem> App::MenuBar() {
    syncFromDisk();
    LayerP l = activeLayer();
    bool noL = !l, noLayers = layers.empty();
    int n = (int)layers.size();
    return {
        MI::Submenu("&File",
                    {
                        MI::Item("&Open Files...\tCtrl+O", cmdOpen),
                        MI::Item("Open &Folder...\tCtrl+Shift+O", cmdOpenFolder),
                        MI::Separator(),
                        MI::Item("&Reload All\tF5", cmdReload, false, noLayers),
                        MI::Item("&Close Active Layer\tDel", cmdCloseLayer, false, noL),
                        MI::Item("Close &All\tCtrl+Shift+W", cmdCloseAll, false, noLayers),
                        MI::Separator(),
                        MI::Item("&Export View as PNG...\tCtrl+E", cmdExportPNG, false, noLayers),
                        MI::Item("Copy &Info Panel Text\tCtrl+C", cmdCopyInfo),
                        MI::Separator(),
                        MI::Item("E&xit\tAlt+F4", cmdExit),
                    }),
        MI::Submenu("&View",
                    {
                        MI::Item("&Fit All\tF", cmdFit),
                        MI::Item("Fit &Active Layer\tShift+F", cmdFitLayer, false, noL),
                        MI::Item("Zoom &In\t+", cmdZoomIn),
                        MI::Item("Zoom &Out\t-", cmdZoomOut),
                        MI::Separator(),
                        MI::Item("&Bottom View (mirror)\tB", cmdMirror, mirror),
                        MI::Item("&Rotate 90\xC2\xB0\tR", cmdRotate),
                        MI::Separator(),
                        MI::Item("Out&line Mode\tO", cmdOutline, outline),
                        MI::Item("&Transparent Layers\tT", cmdTransparent, transparent),
                        MI::Item("Show Ori&gin Marker", cmdOrigin, showOrigin),
                        MI::Separator(),
                        MI::Submenu("&Units", {MI::Item("&Millimetres", cmdUnitsMM, units == "mm"),
                                               MI::Item("&Inches / mils", cmdUnitsInch, units == "inch")}),
                        MI::Submenu("Backgroun&d", {MI::Item("Black", cmdBg0, bgIndex == 0),
                                                    MI::Item("Dark gray", cmdBg1, bgIndex == 1),
                                                    MI::Item("White", cmdBg2, bgIndex == 2)}),
                    }),
        MI::Submenu("&Tools",
                    {
                        MI::Item("&Pan\tP", cmdToolPan, tool == Tool::Pan),
                        MI::Item("&Zoom Box\tZ", cmdToolZoom, tool == Tool::Zoom),
                        MI::Item("&Measure\tM", cmdToolMeasure, tool == Tool::Measure),
                        MI::Item("&Query Object\tQ", cmdToolQuery, tool == Tool::Query),
                        MI::Item("&Align Layers\tL", cmdToolAlign, tool == Tool::Align, noLayers),
                        MI::Item("&Undo Alignment\tCtrl+Z", cmdUndoAlign, false, alignUndo.empty()),
                        MI::Separator(),
                        MI::Item("&Snap to Pads / Track Ends\tS", cmdSnap, snap),
                        MI::Item("&Clear Measurement / Selection\tEsc", cmdClearMeasure),
                    }),
        MI::Submenu("&Layers",
                    {
                        MI::Item("Show &All\tCtrl+A", cmdShowAll, false, noLayers),
                        MI::Item("&Hide All", cmdHideAll, false, noLayers),
                        MI::Item("Show &Only Active\tDouble-click", cmdSolo, false, noL),
                        MI::Separator(),
                        MI::Item("Move &Up\tCtrl+Up", cmdLayerUp, false, noL || active == 0),
                        MI::Item("Move &Down\tCtrl+Down", cmdLayerDown, false, noL || active == n - 1),
                        MI::Item("&Sort by Layer Stack (keep designs apart)", cmdSortLayers, false, noLayers),
                        MI::Separator(),
                        MI::Item("&Colour...", cmdLayerColor, false, noL),
                        MI::Submenu("O&pacity", opacityMenu(l)),
                        MI::Separator(),
                        MI::Item("Layer &Info\tI", cmdLayerInfo, false, noL),
                        MI::Item("Aperture / &Tool List\tA", cmdApertures, false, noL),
                        MI::Submenu("&Drill Format", drillMenu(l)),
                        MI::Separator(),
                        MI::Item("Reset O&ffset of Selected Layers", cmdResetOffset, false, noL),
                        MI::Item("Reset All Offsets", cmdResetAllOffsets, false, noLayers),
                        MI::Separator(),
                        MI::Item("&Reload Active Layer", cmdReloadLayer, false, noL),
                    }),
        MI::Submenu("&Diff",
                    {
                        MI::Item("&Compare Designs (pair layers)...\tD", cmdDiff, false, n < 2),
                        MI::Item("Pair &Automatically (where designs overlap)", cmdDiffAuto, false, n < 2),
                        MI::Item("Export &Window (drag on board)", cmdDiffExportTool, false, pairs.empty()),
                        MI::Item("Export &Whole Board...", cmdDiffWhole, false, pairs.empty()),
                        MI::Item("&Open Last Export Folder", cmdDiffOpenLast, false, lastDiffDir.empty()),
                        MI::Separator(),
                        MI::Item("&Next Pair\tN", cmdDiffNext, false, !diffMode),
                        MI::Item("&Previous Pair\tShift+N", cmdDiffPrev, false, !diffMode),
                        MI::Item("Show &All Pairs", cmdDiffShowAll, false, !diffMode),
                        MI::Separator(),
                        MI::Item("&Swap Red / Yellow", cmdDiffSwap, false, !diffMode),
                        MI::Item("Show &Layer Name Table", cmdShowLayerMap),
                        MI::Item("Selected Layers Are &Red", cmdDiffRed, false, noL),
                        MI::Item("Selected Layers Are &Yellow", cmdDiffYellow, false, noL),
                        MI::Separator(),
                        MI::Item("E&xit Diff Mode (restore colours)", cmdDiffExit, false, !diffMode),
                    }),
        MI::Submenu(
            "&Settings",
            {
                MI::Item("Diff &Output Folder...", cmdSetOutDir),
                MI::Item("    " + su::ReplaceAll(ElidePath(effectiveDiffDir(), 60), "&", "&&"), cmdOutDirInfo, false, true),
                MI::Item("Open Output Folder", cmdOpenOutDir),
                MI::Item("Use Default Folder (Documents\\GerberView Diff)", cmdResetOutDir, false, diffOutDir.empty()),
                MI::Separator(),
                MI::Item("Ask for a Folder on Every Export", cmdToggleAskDir, diffAskFolder),
                MI::Item("Open Folder After Export", cmdToggleOpenAfter, diffOpenAfter),
                MI::Submenu("Diff Image &Resolution", {MI::Item("2000 px (long side)", cmdDiffRes2k, diffRes == 2000),
                                                       MI::Item("4000 px", cmdDiffRes4k, diffRes == 4000),
                                                       MI::Item("8000 px", cmdDiffRes8k, diffRes == 8000),
                                                       MI::Item("12000 px", cmdDiffRes12k, diffRes == 12000)}),
                MI::Separator(),
                MI::Item("Show All Settings\tCtrl+,", cmdShowSettings),
            }),
        MI::Submenu("&Help", {MI::Item("&Mouse && Keyboard...\tF1", cmdHelpKeys),
                              MI::Item(std::string("&About ") + AppName, cmdAbout)}),
    };
}

std::vector<MenuItem> App::layerPopup(int idx) {
    LayerP l = layers[idx];
    int n = (int)layers.size();
    std::vector<MenuItem> items = {
        MI::Item("Colour...", cmdLayerColor),
        MI::Submenu("Opacity", opacityMenu(l)),
        MI::Separator(),
        MI::Item("Show Only This Layer", cmdSolo),
        MI::Item("Show All Layers", cmdShowAll),
        MI::Separator(),
        MI::Item("Move Up", cmdLayerUp, false, idx == 0),
        MI::Item("Move Down", cmdLayerDown, false, idx == n - 1),
        MI::Separator(),
        MI::Item("Layer Info", cmdLayerInfo),
        MI::Item("Aperture / Tool List", cmdApertures),
        MI::Item("Zoom to Layer", cmdFitLayer),
        MI::Separator(),
        MI::Item("Align Selected Layer(s)...\tL", cmdToolAlign),
        MI::Item("Reset Offset", cmdResetOffset),
        MI::Separator(),
        MI::Submenu("Diff: Pair With", partnerMenu(l)),
        MI::Item("Diff: Unpair", cmdDiffUnpair, false, partner(l) == nullptr),
        MI::Item("Diff: Selected Layers Are Red", cmdDiffRed),
        MI::Item("Diff: Selected Layers Are Yellow", cmdDiffYellow),
    };
    if (l->L->IsDrill) items.push_back(MI::Submenu("Drill Format", drillMenu(l)));
    items.push_back(MI::Separator());
    items.push_back(MI::Item("Reload", cmdReloadLayer));
    items.push_back(MI::Item("Close", cmdCloseLayer));
    return items;
}

std::vector<MenuItem> App::canvasPopup() {
    return {
        MI::Item("Fit All\tF", cmdFit),
        MI::Item("Zoom In\t+", cmdZoomIn),
        MI::Item("Zoom Out\t-", cmdZoomOut),
        MI::Separator(),
        MI::Item("Pan\tP", cmdToolPan, tool == Tool::Pan),
        MI::Item("Zoom Box\tZ", cmdToolZoom, tool == Tool::Zoom),
        MI::Item("Measure\tM", cmdToolMeasure, tool == Tool::Measure),
        MI::Item("Query\tQ", cmdToolQuery, tool == Tool::Query),
        MI::Item("Align Layers\tL", cmdToolAlign, tool == Tool::Align),
        MI::Separator(),
        MI::Item("Bottom View\tB", cmdMirror, mirror),
        MI::Item("Clear Measurement / Selection\tEsc", cmdClearMeasure),
        MI::Item("Copy Coordinates Here", cmdCopyCoord),
    };
}

// Executes a menu / toolbar command.
void App::Command(int id) {
    LayerP l = activeLayer();
    if (id >= cmdOpacityBase && id <= cmdOpacityBase + 10) {
        if (l) {
            l->Opacity = double(id - cmdOpacityBase) / 10;
            invalidate();
        }
        return;
    }
    if (id >= cmdDrillBase && id < cmdDrillBase + 100) {
        drillCommand(l, id);
        return;
    }
    if (id >= cmdPairBase && id < cmdPairBase + (int)layers.size()) {
        pairWith(layers[id - cmdPairBase]);
        return;
    }
    switch (id) {
        case cmdOpen: {
            auto files = host->OpenFiles();
            if (!files.empty()) OpenPaths(files);
            break;
        }
        case cmdOpenFolder: {
            std::string dir = host->OpenFolder("Select a folder containing Gerber / drill files");
            if (!dir.empty()) OpenPaths({dir});
            break;
        }
        case cmdReload: reloadAll(); break;
        case cmdReloadLayer:
            if (l) reloadLayers({l});
            break;
        case cmdCloseLayer:
            if (l) removeLayer(active);
            break;
        case cmdCloseAll:
            layers.clear();
            active = -1;
            clearSelection();
            hasMeasure = measuring = false;
            showInfoDefault();
            updateTitle();
            invalidate();
            break;
        case cmdExportPNG: exportPNG(); break;
        case cmdCopyInfo: copyInfo(); break;
        case cmdExit:
            saveSettings();
            host->Quit();
            break;

        case cmdFit: fitBox(contentBox(true)); break;
        case cmdFitLayer:
            if (l) fitBox(l->L->Box);
            break;
        case cmdZoomIn: {
            Rect c = canvasRect();
            zoomAt(c.X0 + c.Dx() / 2, c.Y0 + c.Dy() / 2, 1.5);
            break;
        }
        case cmdZoomOut: {
            Rect c = canvasRect();
            zoomAt(c.X0 + c.Dx() / 2, c.Y0 + c.Dy() / 2, 1 / 1.5);
            break;
        }
        case cmdMirror: {
            Rect c = canvasRect();
            Pt ctr = toWorld(c.X0 + c.Dx() / 2, c.Y0 + c.Dy() / 2);
            mirror = !mirror;
            cx = ctr.X;
            cy = ctr.Y;
            setStatus(mirror ? "Bottom view: X is mirrored, layer stack reversed" : "Top view");
            break;
        }
        case cmdRotate:
            rot = (rot + 1) % 4;
            invalidate();
            break;
        case cmdOutline:
            outline = !outline;
            invalidate();
            break;
        case cmdTransparent:
            transparent = !transparent;
            invalidate();
            break;
        case cmdOrigin:
            showOrigin = !showOrigin;
            invalidate();
            break;
        case cmdUnits:
            units = units == "mm" ? "inch" : "mm";
            refreshInfo();
            break;
        case cmdUnitsMM:
            units = "mm";
            refreshInfo();
            break;
        case cmdUnitsInch:
            units = "inch";
            refreshInfo();
            break;
        case cmdBg0:
        case cmdBg1:
        case cmdBg2:
            bgIndex = id - cmdBg0;
            invalidate();
            break;

        case cmdToolPan: setTool(Tool::Pan); break;
        case cmdToolZoom: setTool(Tool::Zoom); break;
        case cmdToolMeasure: setTool(Tool::Measure); break;
        case cmdToolQuery: setTool(Tool::Query); break;
        case cmdSnap:
            snap = !snap;
            setStatus(snap ? "Snapping on" : "Snapping off");
            break;
        case cmdClearMeasure:
            measuring = hasMeasure = false;
            clearSelection();
            showInfoDefault();
            invalidate();
            break;

        case cmdShowAll:
            for (auto& x : layers) x->Visible = true;
            invalidate();
            break;
        case cmdHideAll:
            for (auto& x : layers) x->Visible = false;
            invalidate();
            break;
        case cmdSolo:
            for (size_t i = 0; i < layers.size(); i++) layers[i]->Visible = (int)i == active;
            invalidate();
            break;
        case cmdLayerUp: moveLayer(active, active - 1); break;
        case cmdLayerDown: moveLayer(active, active + 1); break;
        case cmdSortLayers: sortLayers(); break;
        case cmdLayerColor:
            if (l) {
                RGBA c;
                if (host->PickColor(l->Color, c)) {
                    l->Color = c;
                    invalidate();
                }
            }
            break;
        case cmdLayerInfo:
            if (l) showLayerInfo(l);
            break;
        case cmdApertures:
            if (l) showApertures(l);
            break;
        case cmdCopyCoord: {
            Pt p = toWorld(pressX, pressY);
            host->SetClipboard(fmtXY(p));
            setStatus("Copied " + fmtXY(p));
            break;
        }

        case cmdToolAlign:
            if (!layers.empty()) startAlign();
            break;
        case cmdUndoAlign: undoAlign(); break;
        case cmdResetOffset: resetOffsets(movingLayers()); break;
        case cmdResetAllOffsets: resetOffsets(layers); break;
        case cmdDiff: startDiff(false); break;
        case cmdDiffAuto: startDiff(true); break;
        case cmdSetOutDir: {
            std::string d =
                host->OpenFolder("Choose the fixed folder for diff results (each export gets its own sub-folder)");
            if (!d.empty()) {
                diffOutDir = d;
                diffAskFolder = false;
                saveSettings();
                setStatus("Diff output folder: " + d);
                showSettings();
            }
            break;
        }
        case cmdOpenOutDir: {
            std::string d = effectiveDiffDir();
            fio::MkdirAll(d);
            host->ShowFolder(d);
            break;
        }
        case cmdResetOutDir:
            diffOutDir.clear();
            saveSettings();
            showSettings();
            break;
        case cmdToggleAskDir:
            diffAskFolder = !diffAskFolder;
            saveSettings();
            showSettings();
            break;
        case cmdToggleOpenAfter:
            diffOpenAfter = !diffOpenAfter;
            saveSettings();
            showSettings();
            break;
        case cmdShowSettings: showSettings(); break;
        case cmdShowLayerMap: showLayerMap(); break;
        case cmdDiffExportTool:
            showDiffInfo();
            askExportArea();
            break;
        case cmdDiffExit: exitDiff(); break;
        case cmdDiffSwap: swapDiffGroups(); break;
        case cmdDiffNext: stepPair(1); break;
        case cmdDiffPrev: stepPair(-1); break;
        case cmdDiffShowAll:
            diffCur = 0;
            stepPair(-1);
            break;
        case cmdDiffRed: setGroup(1); break;
        case cmdDiffYellow: setGroup(2); break;
        case cmdDiffUnpair: unpair(); break;
        case cmdDiffOpenLast:
            if (!lastDiffDir.empty()) host->ShowFolder(lastDiffDir);
            break;
        case cmdDiffWhole: {
            BBox b = contentBox(true);
            if (!b.IsEmpty()) {
                // fit the board first so the window lies inside the canvas
                fitBox(b);
                double x0, y0, x1, y1;
                toWin({b.MinX, b.MinY}, x0, y0);
                toWin({b.MaxX, b.MaxY}, x1, y1);
                Rect r((int)std::floor(std::min(x0, x1)), (int)std::floor(std::min(y0, y1)),
                       (int)std::ceil(std::max(x0, x1)), (int)std::ceil(std::max(y0, y1)));
                exportDiffWindow(r);
            }
            break;
        }
        case cmdDiffRes2k:
        case cmdDiffRes4k:
        case cmdDiffRes8k:
        case cmdDiffRes12k:
            diffRes = id == cmdDiffRes2k ? 2000 : id == cmdDiffRes4k ? 4000 : id == cmdDiffRes8k ? 8000 : 12000;
            saveSettings();
            if (infoMode == "diff") showDiffInfo();
            break;
        case cmdHelpKeys: showHelp(); break;
        case cmdAbout:
            host->Message(std::string("About ") + AppName,
                          std::string(AppName) + " " + Version +
                              "\n\nA fast Gerber RS-274X / X2 and Excellon drill viewer.\n\n"
                              "Supports apertures, aperture macros, regions, arcs, step & repeat, block apertures, "
                              "polarity, X2 attributes (nets, components, pins), Excellon slots and routing, and "
                              "Allegro nc_param.txt.\n\nC++17 port of GerberView 1.4.9. Fonts: Go fonts (BSD license).");
            break;
    }
}

static const std::vector<InfoLine>& helpLines() {
    static const std::vector<InfoLine> h = {
        {"Mouse", "", true},
        {"Wheel / pinch", "Zoom at cursor"},
        {"Shift + wheel", "Pan sideways"},
        {"Middle / right drag", "Pan (any tool)"},
        {"Left drag", "Pan, or zoom rectangle"},
        {"Left click", "Measure point / query object"},
        {"Right click", "Context menu"},
        {"Layer list", "", true},
        {"Checkbox", "Show / hide layer"},
        {"Colour swatch", "Change colour"},
        {"Double-click", "Show only this (again: all)"},
        {"Drag a row", "Reorder (top = drawn on top)"},
        {"Keyboard", "", true},
        {"F / Home", "Fit all  (Shift+F: active layer)"},
        {"+  /  -", "Zoom in / out"},
        {"Arrow keys", "Pan"},
        {"P  Z  M  Q", "Pan / Zoom box / Measure / Query"},
        {"B", "Bottom view (mirror)"},
        {"R", "Rotate view 90\xC2\xB0"},
        {"O / T", "Outline mode / transparent"},
        {"U", "Toggle mm / inch"},
        {"S", "Toggle snapping (Shift: no snap)"},
        {"Space", "Show / hide active layer"},
        {"1 \xE2\x80\xA6 9", "Show / hide layer n"},
        {"PgUp / PgDn", "Previous / next layer"},
        {"Ctrl+Up / Down", "Move active layer"},
        {"I / A", "Layer info / aperture list"},
        {"L", "Align layers (pad to pad)"},
        {"Ctrl+Z", "Undo alignment"},
        {"Ctrl+Shift+arrows", "Nudge selected layers 1 px"},
        {"Ctrl / Shift+click row", "Multi-select layers"},
        {"D", "Diff: pair designs, then drag window"},
        {"N / Shift+N", "Diff: next / previous pair"},
        {"Esc", "Clear measurement, selection"},
        {"Del", "Close active layer"},
        {"Ctrl+O", "Open files (Ctrl+Shift+O folder)"},
        {"F5", "Reload all from disk"},
        {"Ctrl+E", "Export view as PNG"},
        {"Ctrl+C", "Copy info panel text"},
    };
    return h;
}

void App::showHelp() {
    infoTitle = "Shortcuts";
    infoMode = "help";
    infoTop = 0;
    info = helpLines();
    invalidate();
}

void App::setTool(Tool t) {
    if (t != Tool::Align) alignRestore();
    tool = t;
    measuring = false;
    hasSnap = false;
    invalidate();
}

void App::drillCommand(const LayerP& l, int id) {
    if (!l || !l->L->IsDrill) return;
    gerber::DrillFormat f = l->L->DrillFmt;
    if (id == cmdDrillAuto) {
        l->Override.reset();
    } else if (id == cmdDrillLeading) {
        f.Zeros = 'L';
        l->Override = std::make_shared<gerber::DrillFormat>(f);
    } else if (id == cmdDrillTrailing) {
        f.Zeros = 'T';
        l->Override = std::make_shared<gerber::DrillFormat>(f);
    } else if (id >= cmdDrillFmt0 && id < cmdDrillFmt0 + nDrillFormats) {
        auto& df = drillFormats[id - cmdDrillFmt0];
        f.Metric = df.metric;
        f.Int = df.i;
        f.Dec = df.d;
        l->Override = std::make_shared<gerber::DrillFormat>(f);
    } else {
        return;
    }
    reloadLayers({l});
    setStatus("Drill format: " + l->L->Format);
    showLayerInfo(l);
}

void App::moveLayer(int from, int to) {
    int n = (int)layers.size();
    if (from < 0 || from >= n || to < 0 || to >= n || from == to) return;
    LayerP l = layers[from];
    layers.erase(layers.begin() + from);
    layers.insert(layers.begin() + to, l);
    active = to;
    ensureRowVisible(to);
    invalidate();
}

void App::ensureRowVisible(int i) {
    int vis = visibleRows();
    if (i < listTop) listTop = i;
    else if (i >= listTop + vis) listTop = i - vis + 1;
}

void App::removeLayer(int i) {
    if (i < 0 || i >= (int)layers.size()) return;
    if (hasSelected && selected.layer == layers[i]) clearSelection();
    layers.erase(layers.begin() + i);
    if (active >= (int)layers.size()) active = (int)layers.size() - 1;
    showInfoDefault();
    updateTitle();
    invalidate();
}

void App::exportPNG() {
    if (layers.empty()) return;
    std::string def = "view.png";
    if (LayerP l = activeLayer()) def = su::TrimSuffix(l->L->Name, su::Ext(l->L->Name)) + ".png";
    std::string path = host->SaveFile("Export view as PNG", def, "PNG image", "*.png");
    if (path.empty()) return;
    if (!su::HasSuffix(su::ToLower(path), ".png")) path += ".png";
    renderBoard(view());
    if (!png::Write(path, board.Pix.data(), board.W, board.H, board.Stride, 6)) {
        host->Message("Export failed", "Could not write " + path);
        return;
    }
    setStatus("Exported " + path);
}

void App::copyInfo() {
    std::string sb;
    if (!infoTitle.empty()) sb += infoTitle + "\r\n";
    for (auto& ln : info) {
        if (ln.Head) sb += "\r\n" + ln.K + "\r\n";
        else if (ln.V.empty()) sb += ln.K + "\r\n";
        else sb += ln.K + "\t" + ln.V + "\r\n";
    }
    host->SetClipboard(sb);
    setStatus("Info panel copied to clipboard");
}

void App::sortLayers() {
    LayerP act = activeLayer();
    SortBlock(layers);
    for (size_t i = 0; i < layers.size(); i++)
        if (layers[i] == act) active = (int)i;
    invalidate();
}

// Keeps load order between batches / designs and sorts each block by layer
// stack (drill, outline, silk, mask, copper, inner, bottom).
void SortBlock(Layers& ls) {
    std::stable_sort(ls.begin(), ls.end(), [](const LayerP& a, const LayerP& b) {
        if (a->batch != b->batch) return a->batch < b->batch;
        if (a->sub != b->sub) return a->sub < b->sub;
        int oa = a->Class.Order(), ob = b->Class.Order();
        if (oa != ob) return oa > ob;
        if (a->Class.Inner != b->Class.Inner) return a->Class.Inner < b->Class.Inner;
        return a->L->Name < b->L->Name;
    });
}

std::string ElidePath(const std::string& p, int n) {
    auto r = su::Runes(p);
    if ((int)r.size() <= n) return p;
    return su::FromRunes(r, 0, n / 3) + "\xE2\x80\xA6" + su::FromRunes(r, r.size() - (n - n / 3 - 1), r.size());
}

void App::showSettings() {
    syncFromDisk();
    infoTitle = "Settings";
    infoMode = "settings";
    infoTop = 0;
    auto onOff = [](bool b) { return std::string(b ? "on" : "off"); };
    std::string out = effectiveDiffDir();
    if (diffOutDir.empty()) out += "  (default)";
    info = {
        {"Diff export", "", true},
        {"Output folder", out},
        {"Ask every time", onOff(diffAskFolder)},
        {"Open when done", onOff(diffOpenAfter)},
        {"Resolution", su::Format("%d px (long side)", diffRes)},
        {"Each export creates a sub-folder named"},
        {"GerberDiff_<red VPC>_vs_<green VPC>_<date>."},
        {"View", "", true},
        {"Units", units},
        {"Background", bgColors[bgIndex % 3].name},
        {"Snapping", onOff(snap)},
        {"Change these in the Settings menu."},
        {"Saved in", SettingsPath()},
    };
    invalidate();
}

}  // namespace app
