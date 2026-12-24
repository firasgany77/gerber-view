// Mouse and keyboard handling.
#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "app.h"

namespace app {

void App::MouseDown(int x, int y, Button b, Mods m) {
    mx = x;
    my = y;
    pressX = x;
    pressY = y;
    lastX = x;
    lastY = y;
    dragBtn = b;
    lastNudge = false;
    bool dbl = false;
    if (b == Button::Left) {
        auto now = std::chrono::steady_clock::now();
        dbl = now - lastClickT < std::chrono::milliseconds(450) && std::abs(lastClickX - x) < 5 &&
              std::abs(lastClickY - y) < 5;
        lastClickT = now;
        lastClickX = x;
        lastClickY = y;
        if (dbl) lastClickT = std::chrono::steady_clock::time_point();
    }

    // toolbar
    if (y < toolbarH()) {
        if (b == Button::Left) {
            auto rects = toolbarLayout();
            auto btns = toolbarButtons();
            for (size_t i = 0; i < rects.size(); i++) {
                if (rects[i].Contains(x, y) && !btns[i].sep) {
                    Command(btns[i].cmd);
                    return;
                }
            }
        }
        return;
    }
    // splitter
    if (splitterRect().Contains(x, y) && b == Button::Left) {
        drag = DragKind::Splitter;
        return;
    }
    // layer list
    if (listRect().Contains(x, y)) {
        int i = rowAt(x, y);
        if (i < 0) return;
        active = i;
        if (b == Button::Right) {
            invalidate();
            int id = host->Popup(layerPopup(i), x, y);
            if (id != 0) Command(id);
            return;
        }
        if (b != Button::Left) return;
        Rect lr = listRect();
        Rect r(lr.X0, lr.Y0 + (i - listTop) * rowH(), lr.X1, lr.Y0 + (i - listTop + 1) * rowH());
        Rect cb, sw;
        rowParts(r, cb, sw);
        Layer& li = *layers[i];
        if (cb.Inset(-px(4)).Contains(x, y)) {
            bool nv = !li.Visible;
            if (li.Sel)
                for (auto& l : layers)
                    if (l->Sel) l->Visible = nv;  // applies to the whole selection
            li.Visible = nv;
        } else if (m & ModCtrl) {
            if (activeLayer() && !IsAnySel(layers)) layers[active]->Sel = true;
            li.Sel = !li.Sel;
            active = i;
            afterSelChange();
        } else if (m & ModShift) {
            int from = lastClickRow;
            if (from < 0 || from >= (int)layers.size()) from = i;
            int lo = std::min(from, i), hi = std::max(from, i);
            for (int k = 0; k < (int)layers.size(); k++) layers[k]->Sel = k >= lo && k <= hi;
            active = i;
            afterSelChange();
            invalidate();
            return;
        } else if (sw.Inset(-px(2)).Contains(x, y)) {
            RGBA c;
            if (host->PickColor(li.Color, c)) li.Color = c;
        } else if (dbl) {
            bool solo = true;
            for (int j = 0; j < (int)layers.size(); j++)
                if (layers[j]->Visible != (j == i)) solo = false;
            for (int j = 0; j < (int)layers.size(); j++) layers[j]->Visible = solo || j == i;
        } else {
            if (!li.Sel) {
                for (auto& l : layers) l->Sel = false;
                li.Sel = true;
            }
            drag = DragKind::Pending;
            dragLayerIdx = i;
            afterSelChange();
            if (tool != Tool::Align) showLayerInfo(layers[i]);
        }
        lastClickRow = i;
        invalidate();
        return;
    }
    // panel elsewhere
    if (panelRect().Contains(x, y)) {
        if (b == Button::Right && infoRect().Contains(x, y)) {
            int id = host->Popup({MenuItem::Item("Copy Info Text\tCtrl+C", cmdCopyInfo)}, x, y);
            if (id != 0) Command(id);
        }
        return;
    }
    // canvas
    if (!canvasRect().Contains(x, y)) return;
    switch (b) {
        case Button::Middle: drag = DragKind::Pan; break;
        case Button::Right: drag = DragKind::Pending; break;
        case Button::Left:
            switch (tool) {
                case Tool::Pan: drag = DragKind::Pan; break;
                case Tool::Zoom:
                case Tool::Diff: drag = DragKind::Pending; break;
                case Tool::Measure: {
                    Pt p = measurePoint(x, y, m);
                    if (!measuring) {
                        measA = measB = p;
                        measuring = true;
                        hasMeasure = false;
                    } else {
                        measB = p;
                        measuring = false;
                        hasMeasure = true;
                        showMeasureInfo();
                    }
                    invalidate();
                    break;
                }
                case Tool::Query: query(x, y); break;
                case Tool::Align: alignClick(x, y, m); break;
            }
            break;
    }
    updateCursor();
}

void App::MouseUp(int x, int y, Button b, Mods m) {
    mx = x;
    my = y;
    DragKind d = drag;
    drag = DragKind::None;
    switch (d) {
        case DragKind::Pan:
            panShiftX = panShiftY = 0;
            invalidate();
            break;
        case DragKind::ZoomBox: {
            Rect r = RectFrom(pressX, pressY, x, y);
            if (r.Dx() > 4 && r.Dy() > 4) {
                Pt p0 = toWorld(r.X0, r.Y0), p1 = toWorld(r.X1, r.Y1);
                Rect c = canvasRect();
                ppm *= std::min(double(c.Dx()) / r.Dx(), double(c.Dy()) / r.Dy());
                clampZoom();
                cx = (p0.X + p1.X) / 2;
                cy = (p0.Y + p1.Y) / 2;
            }
            invalidate();
            break;
        }
        case DragKind::DiffBox: {
            Rect r = RectFrom(pressX, pressY, x, y);
            if (r.Dx() > 6 && r.Dy() > 6) {
                if (diffPicking) regionPicked(toWorld(r.X0, r.Y0), toWorld(r.X1, r.Y1));
                else exportDiffWindow(r);
            }
            break;
        }
        case DragKind::Layer: {
            int to = dropIdx, from = dragLayerIdx;
            if (to > from) to--;
            moveLayer(from, to);
            break;
        }
        case DragKind::Pending:
            if (b == Button::Right && canvasRect().Contains(x, y)) {
                int id = host->Popup(canvasPopup(), x, y);
                if (id != 0) Command(id);
            } else if (b == Button::Left && tool == Tool::Zoom && canvasRect().Contains(pressX, pressY)) {
                zoomAt(x, y, (m & ModShift) ? 0.5 : 2);
            }
            break;
        case DragKind::Splitter: saveSettings(); break;
        default: break;
    }
    updateCursor();
    invalidate();
}

void App::MouseMove(int x, int y, Mods m) {
    int dx = x - lastX, dy = y - lastY;
    mx = x;
    my = y;
    lastX = x;
    lastY = y;
    mouseIn = true;
    bool moved = std::abs(x - pressX) > 4 || std::abs(y - pressY) > 4;

    switch (drag) {
        case DragKind::Pending:
            if (moved) {
                if (listRect().Contains(pressX, pressY)) {
                    drag = DragKind::Layer;
                } else if (dragBtn == Button::Right) {
                    drag = DragKind::Pan;
                    panBy(x - pressX, y - pressY);
                } else if (tool == Tool::Zoom) {
                    drag = DragKind::ZoomBox;
                } else if (tool == Tool::Diff) {
                    drag = DragKind::DiffBox;
                }
            }
            break;
        case DragKind::Pan:
            if (dx != 0 || dy != 0) {
                if (lastRenderMs > 60) {
                    panShiftX += dx;
                    panShiftY += dy;
                }
                panBy(dx, dy);
            }
            break;
        case DragKind::Splitter:
            panelW = x - splitW() / 2;
            clampPanel();
            break;
        case DragKind::Layer: {
            Rect lr = listRect();
            int i = listTop + (y - lr.Y0 + rowH() / 2) / rowH();
            dropIdx = std::max(0, std::min(i, (int)layers.size()));
            break;
        }
        default: break;
    }

    // hover in toolbar
    int hb = -1;
    if (y < toolbarH()) {
        auto rects = toolbarLayout();
        auto btns = toolbarButtons();
        for (size_t i = 0; i < rects.size(); i++)
            if (rects[i].Contains(x, y) && !btns[i].sep) hb = (int)i;
    }
    hoverBtn = hb;

    // measuring rubber band & snapping
    if (tool == Tool::Align && canvasRect().Contains(x, y) && drag == DragKind::None) {
        int stage = alignStage;
        auto f = alignFilter(stage);
        if (stage == 1) snapMatching(x, y, m, f);  // preview the matching reference pad
        else snapPoint(x, y, m, f);
    } else if (tool == Tool::Measure && canvasRect().Contains(x, y)) {
        Pt p = measurePoint(x, y, m);
        if (measuring) {
            measB = p;
            showMeasureInfo();
        }
    } else {
        hasSnap = false;
    }
    updateCursor();
    invalidate();
}

void App::MouseLeave() {
    mouseIn = false;
    hoverBtn = -1;
    invalidate();
}

// Mouse wheel rotation (notches, positive = away from the user).
void App::Wheel(int x, int y, double notches, Mods m) {
    if (listRect().Contains(x, y)) {
        listTop = std::max(0, listTop - (int)std::lround(notches * 2));
    } else if (infoRect().Contains(x, y)) {
        infoTop = std::max(0, infoTop - (int)std::lround(notches * 3));
    } else if (canvasRect().Contains(x, y)) {
        if (m & ModShift) {
            panBy(int(notches * px(60)), 0);
            return;
        }
        zoomAt(x, y, std::pow(1.25, notches));
        if (tool == Tool::Measure) MouseMove(x, y, m);
    }
    invalidate();
}

// A key press (Windows virtual key code). Returns true if handled.
bool App::KeyDown(int key, Mods m) {
    bool ctrl = m & ModCtrl, shift = m & ModShift;
    if (ctrl && shift && (key == KeyArrowLeft || key == KeyArrowRight || key == KeyArrowUp || key == KeyArrowDown)) {
        int dx = key == KeyArrowLeft ? -1 : key == KeyArrowRight ? 1 : 0;
        int dy = key == KeyArrowUp ? -1 : key == KeyArrowDown ? 1 : 0;
        nudge(dx, dy);
        return true;
    }
    lastNudge = false;
    if (ctrl) {
        switch (key) {
            case 'Z': Command(cmdUndoAlign); break;
            case 'O': Command(shift ? cmdOpenFolder : cmdOpen); break;
            case 'E': Command(cmdExportPNG); break;
            case 'C': Command(cmdCopyInfo); break;
            case 'A': Command(cmdShowAll); break;
            case 'W': Command(shift ? cmdCloseAll : cmdCloseLayer); break;
            case 'R': Command(cmdReload); break;
            case KeyOemComma: Command(cmdShowSettings); break;
            case KeyArrowUp: Command(cmdLayerUp); break;
            case KeyArrowDown: Command(cmdLayerDown); break;
            case KeyOemPlus:
            case KeyAdd: Command(cmdZoomIn); break;
            case KeyOemMinus:
            case KeySubtract: Command(cmdZoomOut); break;
            default: return false;
        }
        return true;
    }
    int step = px(80);
    switch (key) {
        case 'F':
        case KeyHome: Command(shift ? cmdFitLayer : cmdFit); break;
        case KeyOemPlus:
        case KeyAdd: Command(cmdZoomIn); break;
        case KeyOemMinus:
        case KeySubtract: Command(cmdZoomOut); break;
        case KeyArrowLeft: panBy(step, 0); break;
        case KeyArrowRight: panBy(-step, 0); break;
        case KeyArrowUp: panBy(0, step); break;
        case KeyArrowDown: panBy(0, -step); break;
        case 'P': Command(cmdToolPan); break;
        case 'Z': Command(cmdToolZoom); break;
        case 'M': Command(cmdToolMeasure); break;
        case 'Q': Command(cmdToolQuery); break;
        case 'B': Command(cmdMirror); break;
        case 'R': Command(cmdRotate); break;
        case 'O': Command(cmdOutline); break;
        case 'T': Command(cmdTransparent); break;
        case 'U': Command(cmdUnits); break;
        case 'S': Command(cmdSnap); break;
        case 'I': Command(cmdLayerInfo); break;
        case 'A': Command(cmdApertures); break;
        case KeyEscape:
            if (diffPicking) {
                diffPicking = false;
                setStatus("Diff: area selection cancelled \xE2\x80\x93 press D to start again");
                showDiffInfo();
                return true;
            }
            if (tool == Tool::Align) {
                if (alignStage == 1 && !alignDrillMove) {
                    alignStage = 0;
                    showAlignInfo(nullptr);
                    return true;
                }
                if (alignDrillMove) {
                    alignRestore();
                    tool = Tool::Pan;
                    alignStage = 0;
                    setStatus("Align cancelled");
                    showInfoDefault();
                    return true;
                }
            }
            Command(cmdClearMeasure);
            break;
        case 'L': Command(cmdToolAlign); break;
        case 'D': Command(cmdDiff); break;
        case 'N': Command(shift ? cmdDiffPrev : cmdDiffNext); break;
        case KeyDelete: Command(cmdCloseLayer); break;
        case KeyF5: Command(cmdReload); break;
        case KeyF1: Command(cmdHelpKeys); break;
        case KeySpace:
            if (LayerP l = activeLayer()) {
                l->Visible = !l->Visible;
                invalidate();
            }
            break;
        case KeyPgUp:
        case KeyPgDn:
            if (!layers.empty()) {
                active += key == KeyPgUp ? -1 : 1;
                int n = (int)layers.size();
                active = (active + n) % n;
                ensureRowVisible(active);
                showLayerInfo(layers[active]);
            }
            break;
        default:
            if (key >= '1' && key <= '9') {
                int i = key - '1';
                if (i < (int)layers.size()) {
                    layers[i]->Visible = !layers[i]->Visible;
                    invalidate();
                }
                return true;
            }
            return false;
    }
    return true;
}

void App::updateCursor() {
    Cursor c = Cursor::Arrow;
    if (drag == DragKind::Pan) c = Cursor::Move;
    else if (drag == DragKind::Splitter || splitterRect().Contains(mx, my)) c = Cursor::SizeWE;
    else if (drag == DragKind::Layer) c = Cursor::Move;
    else if (canvasRect().Contains(mx, my)) c = tool == Tool::Pan ? Cursor::Hand : Cursor::Cross;
    host->SetCursor(c);
}

bool IsAnySel(const Layers& ls) {
    for (auto& l : ls)
        if (l->Sel) return true;
    return false;
}

// Keeps the align tool's moving set in sync with the selection.
void App::afterSelChange() {
    if (tool == Tool::Align) startAlign();  // re-pick the drill layers for the new selection
}

}  // namespace app
