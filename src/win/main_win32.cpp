// Windows front end of GerberView: a single window whose client area is drawn
// entirely by app::App (custom UI), plus native menus, dialogs and clipboard.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../app/app.h"
#include "../util/fileio.h"
#include "../util/strutil.h"

namespace {

const UINT WM_RUN_POSTED = WM_APP + 1;
const int IDI_APPICON = 1;  // see res/gerberview.rc

// ---- UTF-8 <-> UTF-16 ----

std::wstring W(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

std::string U8(const wchar_t* w, int len = -1) {
    if (!w) return std::string();
    if (len < 0) len = (int)wcslen(w);
    if (len == 0) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, len, &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring crlf(const std::string& s) { return W(su::ReplaceAll(s, "\n", "\r\n")); }

class WinHost;
WinHost* g_host = nullptr;

class WinHost : public app::Host {
public:
    HWND hwnd = nullptr;
    HINSTANCE hinst = nullptr;
    std::unique_ptr<app::App> a;
    std::vector<uint8_t> bgra;
    HCURSOR cursor = nullptr;
    std::map<app::Cursor, HCURSOR> cursors;
    bool tracking = false;
    bool ready = false;
    bool inError = false;
    std::map<HMENU, std::vector<int>> menuIDs;  // HMENU -> command IDs it contains (menu bar only)
    COLORREF custColors[16] = {};
    std::mutex postMu;
    std::vector<std::function<void()>> postQ;

    // ---- app::Host ----
    void Invalidate() override {
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    }
    void SetTitle(const std::string& s) override {
        if (hwnd) SetWindowTextW(hwnd, W(s).c_str());
    }
    HCURSOR loadCursor(app::Cursor c) {
        auto it = cursors.find(c);
        if (it != cursors.end()) return it->second;
        LPCWSTR id = IDC_ARROW;
        switch (c) {
            case app::Cursor::Cross: id = IDC_CROSS; break;
            case app::Cursor::Hand: id = IDC_HAND; break;
            case app::Cursor::Move: id = IDC_SIZEALL; break;
            case app::Cursor::SizeWE: id = IDC_SIZEWE; break;
            case app::Cursor::Wait: id = IDC_WAIT; break;
            default: break;
        }
        HCURSOR hc = LoadCursorW(nullptr, id);
        cursors[c] = hc;
        return hc;
    }
    void SetCursor(app::Cursor c) override {
        HCURSOR hc = loadCursor(c);
        if (hc != cursor || c == app::Cursor::Wait) {
            cursor = hc;
            ::SetCursor(hc);
        }
    }
    std::vector<std::string> OpenFiles() override {
        ReleaseCapture();
        std::vector<wchar_t> buf(65536, L'\0');
        static const wchar_t filter[] =
            L"All files (*.*)\0*.*\0"
            L"Gerber and drill files\0*.gbr;*.gbx;*.ger;*.grb;*.art;*.pho;*.gtl;*.gbl;*.gts;*.gbs;*.gto;*.gbo;*.gtp;"
            L"*.gbp;*.gko;*.gm*;*.gml;*.g1;*.g2;*.g3;*.g4;*.g5;*.g6;*.g7;*.g8;*.gp*;*.cmp;*.sol;*.stc;*.sts;*.plc;"
            L"*.pls;*.crc;*.crs;*.top;*.bot;*.drl;*.drd;*.xln;*.exc;*.nc;*.ncd;*.tap;*.txt;*.zip\0"
            L"Zip archives\0*.zip\0\0";
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = filter;
        ofn.nFilterIndex = 1;
        ofn.lpstrFile = buf.data();
        ofn.nMaxFile = (DWORD)buf.size();
        ofn.lpstrTitle = L"Open Gerber / drill files";
        ofn.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY |
                    OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&ofn)) return {};
        // split the double-NUL terminated list: "dir\0file1\0file2\0\0" or "fullpath\0\0"
        std::vector<std::string> parts;
        size_t start = 0;
        for (size_t i = 0; i < buf.size(); i++) {
            if (buf[i] == 0) {
                if (i == start) break;
                parts.push_back(U8(&buf[start], (int)(i - start)));
                start = i + 1;
            }
        }
        if (parts.size() <= 1) return parts;
        std::vector<std::string> out;
        for (size_t i = 1; i < parts.size(); i++) out.push_back(su::PathJoin(parts[0], parts[i]));
        return out;
    }
    std::string OpenFolder(const std::string& title) override {
        ReleaseCapture();
        // modern folder picker (Vista+)
        IFileOpenDialog* dlg = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
            std::string result;
            DWORD opts = 0;
            dlg->GetOptions(&opts);
            dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
            std::wstring t = W(title);
            dlg->SetTitle(t.c_str());
            if (SUCCEEDED(dlg->Show(hwnd))) {
                IShellItem* item = nullptr;
                if (SUCCEEDED(dlg->GetResult(&item))) {
                    PWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                        result = U8(path);
                        CoTaskMemFree(path);
                    }
                    item->Release();
                }
            }
            dlg->Release();
            return result;
        }
        // fallback: classic folder browser
        wchar_t name[MAX_PATH] = {};
        std::wstring t = W(title);
        BROWSEINFOW bi = {};
        bi.hwndOwner = hwnd;
        bi.pszDisplayName = name;
        bi.lpszTitle = t.c_str();
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
        if (!pidl) return "";
        wchar_t path[MAX_PATH * 4] = {};
        std::string out;
        if (SHGetPathFromIDListW(pidl, path)) out = U8(path);
        CoTaskMemFree(pidl);
        return out;
    }
    std::string SaveFile(const std::string& title, const std::string& defName, const std::string& filterName,
                         const std::string& pattern) override {
        ReleaseCapture();
        std::vector<wchar_t> buf(4096, L'\0');
        std::wstring dn = W(defName);
        wcsncpy_s(buf.data(), buf.size(), dn.c_str(), _TRUNCATE);
        std::wstring filter = W(filterName + " (" + pattern + ")");
        filter.push_back(L'\0');
        filter += W(pattern);
        filter.push_back(L'\0');
        filter.push_back(L'\0');
        std::wstring t = W(title), ext = W(su::TrimPrefix(pattern, "*."));
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = filter.c_str();
        ofn.nFilterIndex = 1;
        ofn.lpstrFile = buf.data();
        ofn.nMaxFile = (DWORD)buf.size();
        ofn.lpstrTitle = t.c_str();
        ofn.lpstrDefExt = ext.c_str();
        ofn.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (!GetSaveFileNameW(&ofn)) return "";
        return U8(buf.data());
    }
    bool PickColor(app::RGBA in, app::RGBA& out) override {
        ReleaseCapture();
        CHOOSECOLORW cc = {};
        cc.lStructSize = sizeof(cc);
        cc.hwndOwner = hwnd;
        cc.rgbResult = RGB(in.R, in.G, in.B);
        cc.lpCustColors = custColors;
        cc.Flags = CC_RGBINIT | CC_FULLOPEN;
        if (!ChooseColorW(&cc)) return false;
        out = app::RGBA(GetRValue(cc.rgbResult), GetGValue(cc.rgbResult), GetBValue(cc.rgbResult), 255);
        return true;
    }
    HMENU buildMenu(const std::vector<app::MenuItem>& items, bool popup, bool track) {
        HMENU hm = popup ? CreatePopupMenu() : CreateMenu();
        for (auto& it : items) {
            if (it.Sep) {
                AppendMenuW(hm, MF_SEPARATOR, 0, nullptr);
            } else if (it.HasSub || !it.Sub.empty()) {
                HMENU sub = buildMenu(it.Sub, true, track);
                UINT flags = MF_POPUP | MF_STRING | (it.Disabled ? MF_GRAYED : 0);
                AppendMenuW(hm, flags, (UINT_PTR)sub, W(it.Label).c_str());
            } else {
                UINT flags = MF_STRING | (it.Checked ? MF_CHECKED : 0) | (it.Disabled ? MF_GRAYED : 0);
                AppendMenuW(hm, flags, (UINT_PTR)it.ID, W(it.Label).c_str());
                if (track) menuIDs[hm].push_back(it.ID);
            }
        }
        return hm;
    }
    void buildMenuBar() { SetMenu(hwnd, buildMenu(a->MenuBar(), false, true)); }
    static void flatten(const std::vector<app::MenuItem>& items, std::map<int, app::MenuItem>& m) {
        for (auto& it : items) {
            if (it.HasSub || !it.Sub.empty()) flatten(it.Sub, m);
            else if (!it.Sep) m[it.ID] = it;
        }
    }
    void updateMenuStates(HMENU hm) {
        auto f = menuIDs.find(hm);
        if (f == menuIDs.end() || f->second.empty()) return;
        std::map<int, app::MenuItem> cur;
        flatten(a->MenuBar(), cur);
        for (int id : f->second) {
            auto it = cur.find(id);
            if (it == cur.end()) continue;
            UINT flags = MF_BYCOMMAND | MF_STRING | (it->second.Checked ? MF_CHECKED : 0) |
                         (it->second.Disabled ? MF_GRAYED : 0);
            // ModifyMenu also refreshes the text (e.g. the current output folder)
            ModifyMenuW(hm, (UINT)id, flags, (UINT_PTR)id, W(it->second.Label).c_str());
        }
    }
    int Popup(const std::vector<app::MenuItem>& items, int x, int y) override {
        ReleaseCapture();
        HMENU hm = buildMenu(items, true, false);
        POINT p = {x, y};
        ClientToScreen(hwnd, &p);
        int r = (int)TrackPopupMenuEx(hm, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, hwnd, nullptr);
        DestroyMenu(hm);
        return r;
    }
    void Message(const std::string& title, const std::string& text) override {
        ReleaseCapture();
        MessageBoxW(hwnd, crlf(text).c_str(), W(title).c_str(), MB_OK | MB_ICONINFORMATION);
    }
    void SetClipboard(const std::string& text) override {
        if (!OpenClipboard(hwnd)) return;
        EmptyClipboard();
        std::wstring u = W(text);
        size_t size = (u.size() + 1) * sizeof(wchar_t);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, size);
        if (mem) {
            void* p = GlobalLock(mem);
            if (p) {
                memcpy(p, u.c_str(), size);
                GlobalUnlock(mem);
                if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
            } else {
                GlobalFree(mem);
            }
        }
        CloseClipboard();
    }
    void Quit() override { DestroyWindow(hwnd); }
    void Post(std::function<void()> f) override {
        {
            std::lock_guard<std::mutex> lk(postMu);
            postQ.push_back(std::move(f));
        }
        PostMessageW(hwnd, WM_RUN_POSTED, 0, 0);
    }
    void runPosted() {
        std::vector<std::function<void()>> q;
        {
            std::lock_guard<std::mutex> lk(postMu);
            q.swap(postQ);
        }
        for (auto& f : q) f();
    }
    void ShowFolder(const std::string& path) override {
        ShellExecuteW(hwnd, L"open", W(path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    bool Confirm(const std::string& title, const std::string& text) override {
        ReleaseCapture();
        return MessageBoxW(hwnd, crlf(text).c_str(), W(title).c_str(), MB_OKCANCEL | MB_ICONINFORMATION) == IDOK;
    }

    // ---- window helpers ----
    double dpiScale() {
        typedef UINT(WINAPI * GetDpiForWindowFn)(HWND);
        static auto fn = (GetDpiForWindowFn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
        if (fn && hwnd) {
            UINT d = fn(hwnd);
            if (d > 0) return d / 96.0;
        }
        HDC dc = GetDC(nullptr);
        int d = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(nullptr, dc);
        return d > 0 ? d / 96.0 : 1.0;
    }
    void setWindowIcons(double scale) {
        int bigSz = (int)(32 * scale + 0.5), smallSz = (int)(16 * scale + 0.5);
        HICON hb = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, bigSz, bigSz, LR_DEFAULTCOLOR);
        HICON hs = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, smallSz, smallSz, LR_DEFAULTCOLOR);
        if (hb) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hb);
        if (hs) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hs);
    }
    void syncSize() {
        RECT r;
        GetClientRect(hwnd, &r);
        if (r.right > 0 && r.bottom > 0) a->Resize(r.right, r.bottom);
    }
    void paint() {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        app::Image* img = a->Paint();
        if (img && img->W > 0 && img->H > 0) {
            int w = img->W, h = img->H;
            size_t n = (size_t)w * h * 4;
            if (bgra.size() != n) bgra.resize(n);
            const uint8_t* src = img->Pix.data();
            uint8_t* dst = bgra.data();
            for (size_t i = 0; i + 3 < n; i += 4) {  // RGBA -> BGRA
                dst[i] = src[i + 2];
                dst[i + 1] = src[i + 1];
                dst[i + 2] = src[i];
                dst[i + 3] = 255;
            }
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biHeight = -h;  // top-down
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            StretchDIBits(hdc, 0, 0, w, h, 0, 0, w, h, bgra.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        }
        EndPaint(hwnd, &ps);
    }

    // Logs an error and tells the user, but keeps the viewer running.
    void reportError(const std::string& what) {
        std::string logPath = su::PathJoin(fio::TempDir(), "GerberView-crash.txt");
        std::time_t t = std::time(nullptr);
        char ts[64];
        std::strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%S", std::localtime(&t));
        fio::WriteFile(logPath, std::string(ts) + "\n" + what + "\n");
        if (!inError) {
            inError = true;
            Message(std::string(app::AppName) + " \xE2\x80\x93 internal error",
                    "Something went wrong: " + what + "\n\nDetails were written to:\n" + logPath +
                        "\n\nThe viewer will keep running.");
            inError = false;
        }
    }
};

app::Mods mouseMods(WPARAM wp) {
    app::Mods m = 0;
    if (wp & MK_SHIFT) m |= app::ModShift;
    if (wp & MK_CONTROL) m |= app::ModCtrl;
    if (GetKeyState(VK_MENU) < 0) m |= app::ModAlt;
    return m;
}

app::Mods keyMods() {
    app::Mods m = 0;
    if (GetKeyState(VK_SHIFT) < 0) m |= app::ModShift;
    if (GetKeyState(VK_CONTROL) < 0) m |= app::ModCtrl;
    if (GetKeyState(VK_MENU) < 0) m |= app::ModAlt;
    return m;
}

app::Button button(UINT msg) {
    switch (msg) {
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP: return app::Button::Right;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP: return app::Button::Middle;
        default: return app::Button::Left;
    }
}

std::vector<std::string> dropFiles(HDROP hdrop) {
    std::vector<std::string> out;
    UINT n = DragQueryFileW(hdrop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < n; i++) {
        UINT l = DragQueryFileW(hdrop, i, nullptr, 0);
        std::wstring buf(l + 1, L'\0');
        DragQueryFileW(hdrop, i, &buf[0], l + 1);
        out.push_back(U8(buf.c_str()));
    }
    DragFinish(hdrop);
    return out;
}

// Handles one message. Returns true if handled (ret set), false for DefWindowProc.
bool handle(WinHost& h, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT& ret) {
    app::App& a = *h.a;
    switch (msg) {
        case WM_PAINT: h.paint(); return true;
        case WM_ERASEBKGND: ret = 1; return true;
        case WM_SIZE: {
            int w = LOWORD(lp), ht = HIWORD(lp);
            if (w > 0 && ht > 0) a.Resize(w, ht);
            return true;
        }
        case WM_GETMINMAXINFO: {
            auto mi = (MINMAXINFO*)lp;
            double s = h.ready ? h.dpiScale() : 1.0;
            mi->ptMinTrackSize.x = (LONG)(700 * s);
            mi->ptMinTrackSize.y = (LONG)(440 * s);
            return true;
        }
        case WM_DPICHANGED: {
            double s = LOWORD(wp) / 96.0;
            a.SetScale(s);
            h.setWindowIcons(s);
            const RECT* r = (const RECT*)lp;
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return true;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                ::SetCursor(h.cursor);
                ret = TRUE;
                return true;
            }
            return false;
        case WM_MOUSEMOVE: {
            if (!h.tracking) {
                TRACKMOUSEEVENT tme = {};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                h.tracking = true;
            }
            a.MouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), mouseMods(wp));
            return true;
        }
        case WM_MOUSELEAVE:
            h.tracking = false;
            a.MouseLeave();
            return true;
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
            SetCapture(hwnd);
            a.MouseDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), button(msg), mouseMods(wp));
            return true;
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP:
            if (!(wp & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) ReleaseCapture();
            a.MouseUp(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), button(msg), mouseMods(wp));
            return true;
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL: {
            POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &p);
            double n = GET_WHEEL_DELTA_WPARAM(wp) / 120.0;
            app::Mods m = mouseMods(GET_KEYSTATE_WPARAM(wp));
            if (msg == WM_MOUSEHWHEEL) {
                n = -n;
                m |= app::ModShift;
            }
            a.Wheel(p.x, p.y, n, m);
            return true;
        }
        case WM_KEYDOWN: return a.KeyDown((int)wp, keyMods());
        case WM_COMMAND:
            if (HIWORD(wp) == 0 || HIWORD(wp) == 1) a.Command(LOWORD(wp));
            return true;
        case WM_INITMENUPOPUP: h.updateMenuStates((HMENU)wp); return true;
        case WM_DROPFILES: {
            auto paths = dropFiles((HDROP)wp);
            SetForegroundWindow(hwnd);
            if (!paths.empty()) a.OpenPaths(paths);
            return true;
        }
        case WM_RUN_POSTED: h.runPosted(); return true;
        case WM_CLOSE: a.Close(); return false;  // DefWindowProc destroys the window
        case WM_DESTROY: PostQuitMessage(0); return true;
        default: return false;
    }
}

struct DispatchCtx {
    WinHost* h;
    HWND hwnd;
    UINT msg;
    WPARAM wp;
    LPARAM lp;
    LRESULT ret;
    bool handled;
    std::string error;
};

// C++ exceptions -> error report (the viewer keeps running).
void dispatchCpp(DispatchCtx* c) {
    try {
        c->handled = handle(*c->h, c->hwnd, c->msg, c->wp, c->lp, c->ret);
    } catch (const std::exception& e) {
        c->error = e.what();
        c->handled = true;
    } catch (...) {
        c->error = "unknown exception";
        c->handled = true;
    }
}

#ifdef _MSC_VER
// Structured exceptions (access violations etc.) -> error report, like Go's recover().
int dispatchSEH(DispatchCtx* c) {
    __try {
        dispatchCpp(c);
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return (int)GetExceptionCode();
    }
}
#endif

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WinHost* h = g_host;
    if (!h || !h->a) return DefWindowProcW(hwnd, msg, wp, lp);
    if (!h->hwnd) h->hwnd = hwnd;
    DispatchCtx c{h, hwnd, msg, wp, lp, 0, false, std::string()};
#ifdef _MSC_VER
    int code = dispatchSEH(&c);
    if (code != 0) {
        c.handled = true;
        c.error = su::Format("Windows exception 0x%08X", (unsigned)code);
    }
#else
    dispatchCpp(&c);
#endif
    if (!c.error.empty()) h->reportError(c.error);
    if (!c.handled) return DefWindowProcW(hwnd, msg, wp, lp);
    return c.ret;
}

void setDPIAware() {
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    typedef BOOL(WINAPI * CtxFn)(HANDLE);
    if (auto fn = (CtxFn)GetProcAddress(u32, "SetProcessDpiAwarenessContext")) {
        if (fn((HANDLE)-4)) return;  // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    }
    typedef BOOL(WINAPI * AwareFn)();
    if (auto fn = (AwareFn)GetProcAddress(u32, "SetProcessDPIAware")) fn();
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE, PWSTR, int) {
    setDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    static WinHost host;
    g_host = &host;
    host.hinst = hinst;
    host.a.reset(new app::App(&host));

    host.cursor = host.loadCursor(app::Cursor::Arrow);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst;
    wc.hIcon = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    wc.hIconSm = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hCursor = host.cursor;
    wc.lpszClassName = L"GerberViewMainWindow";
    if (!RegisterClassExW(&wc)) {
        MessageBoxW(nullptr, L"RegisterClassEx failed", L"GerberView", MB_OK);
        return 1;
    }
    std::wstring title = W(std::string(app::AppName) + " " + app::Version);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, hinst, nullptr);
    if (!hwnd) {
        MessageBoxW(nullptr, L"CreateWindowEx failed", L"GerberView", MB_OK);
        return 1;
    }
    host.hwnd = hwnd;

    // scale and size the window for the monitor's DPI
    double scale = host.dpiScale();
    host.a->SetScale(scale);
    host.setWindowIcons(scale);
    RECT wa = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int sw = wa.right - wa.left, sh = wa.bottom - wa.top;
    if (sw <= 0 || sh <= 0) {
        sw = GetSystemMetrics(SM_CXSCREEN);
        sh = GetSystemMetrics(SM_CYSCREEN);
    }
    int w = std::min((int)(1440 * scale), sw * 92 / 100);
    int hh = std::min((int)(920 * scale), sh * 92 / 100);
    SetWindowPos(hwnd, nullptr, wa.left + (sw - w) / 2, wa.top + (sh - hh) / 2, w, hh, SWP_NOZORDER);

    host.buildMenuBar();
    DragAcceptFiles(hwnd, TRUE);
    host.ready = true;
    host.syncSize();
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    // files / folders given on the command line (or dropped on the .exe)
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc > 1) {
        std::vector<std::string> paths;
        for (int i = 1; i < argc; i++) paths.push_back(U8(argv[i]));
        try {
            host.a->OpenPaths(paths);
        } catch (const std::exception& e) {
            host.reportError(e.what());
        }
    }
    if (argv) LocalFree(argv);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (host.a->Busy()) {
        // a diff export is still running: don't wait for it
        ExitProcess(0);
    }
    host.a.reset();
    CoUninitialize();
    return 0;
}
