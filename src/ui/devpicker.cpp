#include "ui/devpicker.h"

#include "input/devices.h"
#include "ui/theme.h"
#include "ui/appicon.h"
#include "core/util.h"

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

constexpr DWORD kWinStyle = WS_POPUP | WS_THICKFRAME;   // 带边框才有系统阴影

namespace devpicker {
namespace {

constexpr int ROWS_PER_PAGE = 12;

struct Item {
    bool           header = false;
    std::wstring   text;      // 分组标题
    devices::Entry entry;
    RECT           rc = {};
};

HWND  g_hwnd = nullptr;
HWND  g_owner = nullptr;
// 关闭模态窗口时把激活状态还给 owner：
// 只 EnableWindow(owner, TRUE) 不会激活它，销毁后焦点会掉到别的进程（比如资源管理器）
static void RestoreOwner() {
    if (!g_owner) return;
    EnableWindow(g_owner, TRUE);
    if (IsWindowVisible(g_owner)) SetForegroundWindow(g_owner);
}
Fonts g_fonts;
int   g_dpi = 96;
double g_s = 1.0;
int   g_W = 600, g_H = 520;
Mode  g_mode = Mode::Mouse;
std::vector<Item> g_items;
int   g_pages = 1;
int   g_page = 0;
RECT  g_btnUp = {}, g_btnDown = {}, g_btnDone = {}, g_listArea = {};

int S(int v) { return (int)lround(v * g_s); }

std::wstring Elide(const std::wstring& s, size_t maxLen) {
    if (s.size() <= maxLen) return s;
    return s.substr(0, maxLen) + L"…";
}

bool Enabled(const devices::Entry& e) {
    switch (g_mode) {
        case Mode::Mouse: return !e.isTablet && !e.excluded;
        case Mode::Tablet: return e.isTablet;
        default: return e.manual;
    }
}

void Toggle(const devices::Entry& e) {
    bool on = !Enabled(e);
    switch (g_mode) {
        case Mode::Mouse:
            if (on) {
                devices::SetTablet(e.key, false);
                devices::SetExcluded(e.key, false);
            } else {
                devices::SetExcluded(e.key, true);
            }
            break;
        case Mode::Tablet:
            devices::SetTablet(e.key, on);
            break;
        default:
            devices::SetManual(e.key, on);
            break;
    }
    devices::Save();
}

void Rebuild() {
    std::vector<devices::Entry> list =
        (g_mode == Mode::All) ? devices::SnapshotAll() : devices::Snapshot();
    std::stable_sort(list.begin(), list.end(), [](const devices::Entry& a, const devices::Entry& b) {
        bool ua = a.kind == devices::Kind::Unknown, ub = b.kind == devices::Kind::Unknown;
        if (ua != ub) return ua;
        return a.name < b.name;
    });

    g_items.clear();
    bool unknownHeader = false, knownHeader = false;
    for (const auto& e : list) {
        bool unknown = e.kind == devices::Kind::Unknown;
        if (g_mode != Mode::All) {
            if (unknown && !unknownHeader) {
                Item h;
                h.header = true;
                h.text = L"未知设备";
                g_items.push_back(h);
                unknownHeader = true;
            }
            if (!unknown && !knownHeader) {
                Item h;
                h.header = true;
                h.text = L"已识别设备";
                g_items.push_back(h);
                knownHeader = true;
            }
        }
        Item it;
        it.entry = e;
        g_items.push_back(it);
    }

    int n = (int)g_items.size();
    g_pages = std::max(1, (n + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE);
    if (g_page >= g_pages) g_page = g_pages - 1;
    if (g_page < 0) g_page = 0;
}

void Layout() {
    int pad = S(16);
    int rowH = S(30);
    int headH = S(72);
    int btnH = S(32);
    int visible = std::min(ROWS_PER_PAGE, std::max(1, (int)g_items.size() - g_page * ROWS_PER_PAGE));
    g_W = S(620);
    g_H = headH + visible * rowH + btnH + pad * 3;
    g_btnUp = {g_W - pad - S(40), pad + S(16), g_W - pad, pad + S(16) + S(26)};
    g_btnDown = {g_W - pad - S(40), headH + visible * rowH + S(6), g_W - pad,
                 headH + visible * rowH + S(6) + S(26)};
    g_btnDone = {g_W - pad - S(90), g_H - pad - S(30), g_W - pad, g_H - pad};
    g_listArea = {pad, headH, g_W - pad - S(52), headH + visible * rowH};

    for (int i = 0; i < visible; ++i) {
        int idx = g_page * ROWS_PER_PAGE + i;
        if (idx >= (int)g_items.size()) break;
        RECT rc = {g_listArea.left, g_listArea.top + i * rowH,
                   g_listArea.right + S(44), g_listArea.top + (i + 1) * rowH};
        g_items[idx].rc = rc;
    }

    RECT orc = {}, work = {};
    GetWindowRect(g_owner ? g_owner : GetForegroundWindow(), &orc);
    HMONITOR mon = MonitorFromRect(&orc, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    work = mi.rcWork;
    const SIZE outer = OuterSizeForClient(g_W, g_H, kWinStyle, g_dpi);
    const int ow = outer.cx, oh = outer.cy;
    int x = orc.left + ((orc.right - orc.left) - ow) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - oh) / 2;
    x = std::clamp<int>(x, (int)work.left + 8,
                        std::max<int>((int)work.left + 8, (int)work.right - ow - 8));
    y = std::clamp<int>(y, (int)work.top + 8,
                        std::max<int>((int)work.top + 8, (int)work.bottom - oh - 8));
    SetWindowPos(g_hwnd, HWND_TOP, x, y, ow, oh, SWP_NOACTIVATE);
}

void DrawCheck(HDC dc, const RECT& rc, bool on) {
    RECT b = {rc.left + S(6), (rc.top + rc.bottom) / 2 - S(8), rc.left + S(6) + S(16),
              (rc.top + rc.bottom) / 2 + S(8)};
    FillRectC(dc, b, on ? theme::Mix(theme::Bg, theme::Hot, 0.80) : theme::Bg);
    FrameRectC(dc, b, on ? theme::Text : theme::Border, 1);
    if (on) {
        HPEN pen = CreatePen(PS_SOLID, std::max(1, S(2)), theme::Bg);
        HGDIOBJ old = SelectObject(dc, pen);
        MoveToEx(dc, b.left + S(4), (b.top + b.bottom) / 2, nullptr);
        LineTo(dc, b.left + S(7), b.bottom - S(5));
        LineTo(dc, b.right - S(4), b.top + S(5));
        SelectObject(dc, old);
        DeleteObject(pen);
    }
}

void PaintAll(HDC dc) {
    FillRectC(dc, {0, 0, g_W, g_H}, theme::Bg);
    FrameRectC(dc, {0, 0, g_W, g_H}, theme::Border, 1);

    RECT title = {S(16), S(12), g_W - S(60), S(40)};
    const wchar_t* t = g_mode == Mode::Mouse ? L"选择鼠标设备"
                       : g_mode == Mode::Tablet ? L"选择数位板设备"
                                                : L"列出所有设备";
    DrawTextLeft(dc, t, title, g_fonts.stat, theme::Text);

    RECT sub = {S(16), S(42), g_W - S(60), S(66)};
    DrawTextLeft(dc,
                 g_mode == Mode::All ? L"选中后会纳入设备表，可再到「数位板」里标记"
                                     : L"在线为白色、离线为灰色；动一下设备，名称会闪绿",
                 sub, g_fonts.label, theme::TextDim);

    uint64_t now = NowMs();
    int rowH = S(30);
    for (int i = 0; i < ROWS_PER_PAGE; ++i) {
        int idx = g_page * ROWS_PER_PAGE + i;
        if (idx >= (int)g_items.size()) break;
        Item& it = g_items[idx];
        if (it.rc.right == 0) continue;

        if (it.header) {
            RECT hr = {it.rc.left, it.rc.top + rowH / 2 - S(9), it.rc.right, it.rc.bottom};
            DrawTextLeft(dc, it.text, hr, g_fonts.label, theme::TextDim);
            HLineC(dc, it.rc.left, it.rc.right, it.rc.bottom - 1,
                   theme::Mix(theme::Bg, theme::Border, 0.25));
            continue;
        }

        if (i % 2 == 0) {
            RECT band = {it.rc.left, it.rc.top, it.rc.right, it.rc.bottom - 1};
            FillRectC(dc, band, theme::Mix(theme::Bg, theme::Text, 0.03));
        }
        DrawCheck(dc, it.rc, Enabled(it.entry));

        bool flash = it.entry.online && now - it.entry.lastTick < 200;
        COLORREF nameColor = flash ? RGB(0x5f, 0xd7, 0x6f)
                                   : (it.entry.online ? theme::Text : theme::TextFaint);
        RECT nr = {it.rc.left + S(34), it.rc.top, it.rc.left + S(320), it.rc.bottom};
        DrawTextLeft(dc, Elide(it.entry.name, 40), nr, g_fonts.body, nameColor);

        RECT vr = {it.rc.left + S(320), it.rc.top, it.rc.right - S(8), it.rc.bottom};
        std::wstring vid = it.entry.vid.empty() ? it.entry.key : it.entry.vid;
        if (it.entry.manual) vid += L"  [手动]";
        DrawTextLeft(dc, Elide(vid, 44), vr, g_fonts.label, theme::TextFaint);
    }

    if (g_pages > 1) {
        DrawTextC(dc, L"↑", g_btnUp, g_fonts.stat, g_page > 0 ? theme::Text : theme::TextFaint);
        DrawTextC(dc, L"↓", g_btnDown, g_fonts.stat,
                  g_page + 1 < g_pages ? theme::Text : theme::TextFaint);
        RECT pr = {S(16), g_btnDown.top, g_btnUp.left, g_btnDown.bottom};
        DrawTextLeft(dc, std::to_wstring(g_page + 1) + L" / " + std::to_wstring(g_pages), pr,
                     g_fonts.label, theme::TextDim);
    }

    FillRectC(dc, g_btnDone, theme::Hot);   // 重要按钮 = 高光色
    FrameRectC(dc, g_btnDone, theme::Border, 1);
    DrawTextC(dc, L"完成", g_btnDone, g_fonts.body, theme::Text);
}

void Reload() {
    Rebuild();
    Layout();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_NCHITTEST:
            // 只取系统阴影与边框，不允许拖动边框改变大小
            return HTCLIENT;
        case WM_CREATE: {
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
            COLORREF bc = theme::Primary;
            DwmSetWindowAttribute(hwnd, 34, &bc, sizeof(bc));
            COLORREF capc = theme::Bg;
            DwmSetWindowAttribute(hwnd, 35, &capc, sizeof(capc));
            COLORREF txtc = theme::Text;
            DwmSetWindowAttribute(hwnd, 36, &txtc, sizeof(txtc));
            g_dpi = DpiOf(hwnd);
            g_s = g_dpi / 96.0;
            CreateFonts(g_fonts, g_dpi);
            SetTimer(hwnd, 1, 60, nullptr);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            BackBuffer bb;
            if (bb.Begin(hwnd)) {
                PaintAll(bb.dc);
                BitBlt(dc, 0, 0, bb.w, bb.h, bb.dc, 0, 0, SRCCOPY);
                bb.End();
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_TIMER:
            if (wParam == 1) InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_LBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_btnDone, pt)) {
                RestoreOwner();
                 DestroyWindow(hwnd);
                return 0;
            }
            if (g_pages > 1) {
                if (PtInRect(&g_btnUp, pt) && g_page > 0) {
                    g_page--;
                    Reload();
                    return 0;
                }
                if (PtInRect(&g_btnDown, pt) && g_page + 1 < g_pages) {
                    g_page++;
                    Reload();
                    return 0;
                }
            }
            for (auto& it : g_items) {
                if (it.header || it.rc.right == 0) continue;
                if (PtInRect(&it.rc, pt)) {
                    Toggle(it.entry);
                    Reload();
                    return 0;
                }
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                RestoreOwner();
                 DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            RestoreOwner();
             DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            DestroyFonts(g_fonts);
            if (g_owner) EnableWindow(g_owner, TRUE);
            g_hwnd = nullptr;
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

void RegisterClass(HINSTANCE inst) {
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"MKStat_DevicePick";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
}

void Open(HWND owner, Mode mode) {
    if (g_hwnd) {
        g_mode = mode;
        g_page = 0;
        Reload();
        SetForegroundWindow(g_hwnd);
        return;
    }
    g_owner = owner;
    g_mode = mode;
    g_page = 0;
    g_hwnd = CreateWindowExW(0, L"MKStat_DevicePick", L"",
                             kWinStyle, 0, 0, 620, 520, owner, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    if (!g_hwnd) return;
    appicon::ApplyToWindow(g_hwnd);
    Reload();
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    EnableWindow(owner, FALSE);
    {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(g_hwnd, 20, &dark, sizeof(dark));
        COLORREF bc = theme::Primary;
        DwmSetWindowAttribute(g_hwnd, 34, &bc, sizeof(bc));
        COLORREF capc = theme::Bg;
        DwmSetWindowAttribute(g_hwnd, 35, &capc, sizeof(capc));
        COLORREF txtc = theme::Text;
        DwmSetWindowAttribute(g_hwnd, 36, &txtc, sizeof(txtc));
    }
    SetForegroundWindow(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void Close() {
    if (g_hwnd) DestroyWindow(g_hwnd);
}

bool IsOpen() { return g_hwnd != nullptr; }

} // namespace devpicker
