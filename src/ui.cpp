#include "ui.h"

#include "app.h"
#include "calendar.h"
#include "config.h"
#include "input.h"
#include "layout.h"
#include "store.h"
#include "theme.h"
#include "util.h"

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

namespace ui {
namespace {

struct Geom {
    int dpi = 96;
    double s = 1.0;
    int pad = 18;
    int panelH = 104;
    int gapPanel = 12;
    int key = 56;
    int gap = 7;
    int W = 1400, H = 620;
    RECT panel = {};
    RECT date = {};
    RECT cellA = {}, cellB = {}, cellC = {};
    RECT grid[2][5] = {};
    RECT btnSettings = {}, btnTotal = {};
    RECT kb = {};
    std::vector<RECT> keys;
};

HWND   g_hwnd = nullptr;
Fonts  g_fonts;
Geom   g_geom;
int    g_page = 0;      // 0=总计, 1=今天, 2=昨天 ...
uint32_t g_viewDay = 0; // 0=总计
int    g_hover = 0;     // 1=设置 2=总计 3=日期

// 翻页：长按加速 + 连点分级
struct NavState {
    uint64_t lastPress = 0;
    int      chain = 0;
    int      lastDir = 0;
    bool     holding = false;
    uint64_t holdStart = 0;
    int      holdDir = 0;
    int      holdPages = 0;
} g_nav;

int MaxPage() {
    uint32_t today = store::TodayKey();
    uint32_t first = store::FirstDayKey();
    if (first == 0) first = today;
    int diff = DayKeyDiff(today, first);
    if (diff < 0) diff = 0;
    return 1 + diff;
}

int KeyCountMax(const Counts& c) {
    int mx = 0;
    for (const auto& k : kbl::Keys()) {
        int id = k.id;
        if (id >= 0 && id < KEY_SLOTS) {
            if (c.kc[id] > (uint64_t)mx) mx = (int)std::min<uint64_t>(c.kc[id], INT_MAX);
        }
    }
    return mx;
}

std::wstring FmtWan(uint64_t v) {
    if (v < 10000) return L"";
    return FmtDouble((double)v / 10000.0, 2) + L"W";
}

std::wstring FmtKm(double meters) {
    if (meters < 1000.0) return L"";
    return FmtDouble(meters / 1000.0, 2) + L"KM";
}

// ---------------- 布局 ----------------
void ComputeGeom(HWND hwnd) {
    Geom g;
    UINT dpi = GetDpiForWindow(hwnd);
    if (dpi == 0) dpi = 96;
    g.dpi = (int)dpi;
    g.s = dpi / 96.0;
    g.pad = (int)lround(18 * g.s);
    g.panelH = (int)lround(120 * g.s);
    g.gapPanel = (int)lround(12 * g.s);

    HMONITOR mon = MonitorFromWindow(hwnd ? hwnd : GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    int workW = mi.rcWork.right - mi.rcWork.left;
    int workH = mi.rcWork.bottom - mi.rcWork.top;

    int best = (int)lround(56 * g.s);
    for (int k = (int)lround(64 * g.s); k >= (int)lround(28 * g.s); --k) {
        int gap = std::max(2, (int)lround(k * 0.13));
        int tw = 2 * g.pad + kbl::Cols * k + (kbl::Cols - 1) * gap;
        int th = 2 * g.pad + g.panelH + g.gapPanel + kbl::Rows * k + (kbl::Rows - 1) * gap;
        if (tw <= workW * 0.96 && th <= workH * 0.94) {
            best = k;
            break;
        }
    }
    g.key = best;
    g.gap = std::max(2, (int)lround(g.key * 0.13));
    g.W = 2 * g.pad + kbl::Cols * g.key + (kbl::Cols - 1) * g.gap;
    g.H = 2 * g.pad + g.panelH + g.gapPanel + kbl::Rows * g.key + (kbl::Rows - 1) * g.gap;

    g.panel = {g.pad, g.pad, g.W - g.pad, g.pad + g.panelH};
    int dateW = (int)lround(232 * g.s);
    g.date = {g.panel.left + 2, g.panel.top + 2, g.panel.left + dateW, g.panel.bottom - 2};

    int panelW = g.panel.right - g.panel.left - dateW;
    int aW = (int)lround(panelW * 0.17);
    int bW = (int)lround(panelW * 0.21);
    g.cellA = {g.date.right, g.panel.top, g.date.right + aW, g.panel.bottom};
    g.cellB = {g.cellA.right, g.panel.top, g.cellA.right + bW, g.panel.bottom};
    g.cellC = {g.cellB.right, g.panel.top, g.panel.right, g.panel.bottom};

    int cw = (g.cellC.right - g.cellC.left) / 4;
    int rh = (g.cellC.bottom - g.cellC.top) / 2;
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 4; ++c) {
            g.grid[r][c] = {g.cellC.left + c * cw, g.cellC.top + r * rh,
                            g.cellC.left + (c + 1) * cw, g.cellC.top + (r + 1) * rh};
        }
    }
    // 设置 / 总计：同一格内并排两个按钮
    {
        const RECT& area = g.grid[0][3];
        int gap = (int)lround(6 * g.s);
        int bw = (area.right - area.left - 3 * gap) / 2;
        int bh = std::min<int>((int)lround(32 * g.s), (int)(area.bottom - area.top) - (int)lround(10 * g.s));
        int cy = (area.top + area.bottom) / 2;
        g.btnSettings = {area.left + gap, cy - bh / 2, area.left + gap + bw, cy + bh / 2};
        g.btnTotal = {area.right - gap - bw, cy - bh / 2, area.right - gap, cy + bh / 2};
    }

    int kbTop = g.panel.bottom + g.gapPanel;
    g.kb = {g.pad, kbTop, g.pad + kbl::Cols * g.key + (kbl::Cols - 1) * g.gap,
            kbTop + kbl::Rows * g.key + (kbl::Rows - 1) * g.gap};

    g.keys.clear();
    g.keys.reserve(kbl::Keys().size());
    for (const auto& k : kbl::Keys()) {
        RECT rc;
        rc.left = g.kb.left + (int)lround(k.x * (g.key + g.gap));
        rc.top = g.kb.top + (int)lround(k.y * (g.key + g.gap));
        rc.right = rc.left + (int)lround(k.w * g.key + (k.w - 1) * g.gap);
        rc.bottom = rc.top + (int)lround(k.h * g.key + (k.h - 1) * g.gap);
        g.keys.push_back(rc);
    }
    g_geom = g;
}

void ApplyWindowSize(HWND hwnd) {
    RECT rc = {0, 0, g_geom.W, g_geom.H};
    DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
    DWORD ex = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    AdjustWindowRectExForDpi(&rc, style, FALSE, ex, g_geom.dpi);
    SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// ---------------- 绘制 ----------------
void DrawValueCell(HDC dc, const RECT& r, const std::wstring& label, const std::wstring& value,
                   const std::wstring& sub, HFONT valueFont) {
    int h = r.bottom - r.top;
    bool big = h >= (int)lround(84 * g_geom.s);
    int labelH = (int)lround((big ? 18 : 14) * g_geom.s);
    int valueH = (int)lround((big ? 34 : 24) * g_geom.s);
    int subH = (int)lround((big ? 18 : 14) * g_geom.s); // 始终预留，保证同一行数值对齐
    int top = r.top + (h - (labelH + valueH + subH)) / 2;
    int left = r.left + (int)lround(12 * g_geom.s);
    int right = r.right - (int)lround(6 * g_geom.s);

    RECT lr = {left, top, right, top + labelH};
    DrawTextLeft(dc, label, lr, g_fonts.label, theme::TextDim);

    RECT vr = {left, lr.bottom, right, lr.bottom + valueH};
    DrawTextLeft(dc, value, vr, valueFont, theme::Text,
                 DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    if (!sub.empty()) {
        RECT sr = {left, vr.bottom, right, vr.bottom + subH};
        DrawTextLeft(dc, sub, sr, g_fonts.tiny, theme::TextFaint);
    }
}

void DrawPanelButton(HDC dc, const RECT& r, const wchar_t* text, bool hover) {
    FillRectC(dc, r, hover ? theme::Mix(theme::Bg, theme::Primary, 0.85)
                           : theme::Mix(theme::Bg, theme::Primary, 0.45));
    FrameRectC(dc, r, hover ? theme::Text : theme::Border, 1);
    DrawTextC(dc, text, r, g_fonts.stat, hover ? theme::Text : theme::TextDim,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

void PaintPanel(HDC dc) {
    const Geom& g = g_geom;
    FillRectC(dc, g.panel, theme::PanelBg);
    FrameRectC(dc, g.panel, theme::Border, 1);

    Counts c;
    store::GetDay(g_viewDay, c);

    // ----- 左上角：总计 / 日期 -----
    std::wstring title = g_viewDay == 0 ? L"总计" : FmtDate(g_viewDay);
    RECT tr = {g.date.left + (int)lround(14 * g.s), g.date.top + (int)lround(8 * g.s), g.date.right,
               g.date.top + (int)lround(50 * g.s)};
    DrawTextLeft(dc, title, tr, g_fonts.title, g_hover == 3 ? theme::Hot : theme::Text);

    std::wstring sub;
    if (g_viewDay == 0) {
        sub = L"共 " + FmtU64((uint64_t)store::DayCount()) + L" 天记录";
    } else {
        int y, m, d;
        SplitDayKey(g_viewDay, y, m, d);
        sub = FmtWeekdayCn(WeekdayMon(y, m, d));
        sub += L" · 第 " + std::to_wstring(g_page + 1) + L" 页";
    }
    RECT sr = {g.date.left + (int)lround(14 * g.s), g.date.top + (int)lround(54 * g.s),
               g.date.right - (int)lround(6 * g.s), g.date.bottom - (int)lround(4 * g.s)};
    DrawTextLeft(dc, sub, sr, g_fonts.label, theme::TextDim);

    // ----- 第一格：键盘 -----
    DrawValueCell(dc, g.cellA, L"键盘敲击", FmtU64(c.keys), FmtWan(c.keys), g_fonts.big);
    VLineC(dc, g.panel.top + (int)lround(10 * g.s), g.panel.bottom - (int)lround(10 * g.s),
           g.cellA.right, theme::Mix(theme::PanelBg, theme::Border, 0.30));

    // ----- 第二格：鼠标移动 -----
    DrawValueCell(dc, g.cellB, L"鼠标移动", FmtDist(c.moveM, 2) + L" M", FmtKm(c.moveM),
                  g_fonts.big);
    VLineC(dc, g.panel.top + (int)lround(10 * g.s), g.panel.bottom - (int)lround(10 * g.s),
           g.cellB.right, theme::Mix(theme::PanelBg, theme::Border, 0.30));

    // ----- 第三格：2 行 -----
    struct Item {
        int r, c;
        const wchar_t* label;
        uint64_t v;
    };
    Item items[7] = {
        {0, 0, L"左键", c.lb},
        {0, 1, L"右键", c.rb},
        {0, 2, L"中键", c.mb},
        {1, 0, L"前进", c.forward},
        {1, 1, L"后退", c.back},
        {1, 2, L"滚轮上", c.wUp},
        {1, 3, L"滚轮下", c.wDn},
    };
    for (const auto& it : items) {
        DrawValueCell(dc, g.grid[it.r][it.c], it.label, FmtU64(it.v), FmtWan(it.v),
                      g_fonts.stat);
    }
    DrawPanelButton(dc, g.btnSettings, L"设置", g_hover == 1);
    DrawPanelButton(dc, g.btnTotal, L"总计", g_hover == 2);

    // 网格分隔线
    COLORREF div = theme::Mix(theme::PanelBg, theme::Border, 0.30);
    for (int cc = 1; cc < 4; ++cc) {
        int x = g.cellC.left + cc * ((g.cellC.right - g.cellC.left) / 4);
        VLineC(dc, g.panel.top + (int)lround(18 * g.s), g.panel.bottom - (int)lround(18 * g.s), x,
               div);
    }
    HLineC(dc, g.cellC.left, g.cellC.right, g.cellC.top + (g.cellC.bottom - g.cellC.top) / 2, div);
}

void DrawKeyboard(HDC dc) {
    const Geom& g = g_geom;
    Counts c;
    store::GetDay(g_viewDay, c);
    int maxCount = KeyCountMax(c);
    const auto& keys = kbl::Keys();

    for (size_t i = 0; i < keys.size() && i < g.keys.size(); ++i) {
        const KeyDef& k = keys[i];
        const RECT& rc = g.keys[i];
        uint64_t cnt = (k.id >= 0 && k.id < KEY_SLOTS) ? c.kc[k.id] : 0;

        double ratio = maxCount > 0 ? (double)cnt / (double)maxCount : 0.0;
        double t = ratio > 0 ? std::pow(ratio, 0.45) : 0.0;
        COLORREF fill = theme::Heat(t);
        FillRectC(dc, rc, fill);
        COLORREF keyBorder = t > 0.62 ? theme::Border : theme::KeyBorder;
        FrameRectC(dc, rc, keyBorder, 1);
        COLORREF labelColor = theme::OnFill(fill);
        COLORREF countColor = cnt ? theme::OnFillDim(fill) : theme::TextFaint;

        int h = rc.bottom - rc.top;
        int w = rc.right - rc.left;
        int labelH = (int)lround(h * 0.52);
        RECT lr = {rc.left + 2, rc.top + 2, rc.right - 2, rc.top + 2 + labelH};
        const wchar_t* label = k.label;

        HFONT font = g_fonts.key;
        SIZE sz = {};
        HGDIOBJ old = SelectObject(dc, g_fonts.key);
        GetTextExtentPoint32W(dc, label, (int)wcslen(label), &sz);
        SelectObject(dc, old);
        if (sz.cx > w - 6) {
            font = g_fonts.keySm;
            old = SelectObject(dc, g_fonts.keySm);
            GetTextExtentPoint32W(dc, label, (int)wcslen(label), &sz);
            SelectObject(dc, old);
        }
        DrawTextC(dc, label, lr, font, labelColor,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

        if (h >= 34) {
            RECT cr = {rc.left + 2, rc.bottom - (int)lround(h * 0.38) - 2, rc.right - 2,
                       rc.bottom - 2};
            DrawTextC(dc, std::to_wstring(cnt), cr, g_fonts.keyCount, countColor,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }
}

void PaintAll(HDC dc) {
    FillRectC(dc, {0, 0, g_geom.W, g_geom.H}, theme::Bg);
    PaintPanel(dc);
    DrawKeyboard(dc);
}

void UpdateViewDay() {
    if (g_page <= 0) {
        g_page = 0;
        g_viewDay = 0;
    } else {
        g_viewDay = DayKeyAddDays(store::TodayKey(), -(g_page - 1));
    }
}

// ---------------- 翻页 ----------------
void StepPages(int delta) {
    if (!g_hwnd || delta == 0) return;
    int maxPage = MaxPage();
    int page = std::clamp(g_page + delta, 0, maxPage);
    if (page == g_page) return;
    g_page = page;
    UpdateViewDay();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void StopHold() {
    g_nav.holding = false;
    g_nav.holdPages = 0;
    if (g_hwnd) KillTimer(g_hwnd, 3);
}

// 连点分级：1~3 次 1 页；4~8 次 2 页；9~13 次 5 页；14~18 次 10 页；19 次起 20 页
void HandlePageKey(int dir) {
    uint64_t now = NowMs();
    if (g_nav.lastDir != 0 && dir != g_nav.lastDir) g_nav.chain = 0;
    if (g_nav.lastPress != 0 && now - g_nav.lastPress > 180) g_nav.chain = 0;
    g_nav.chain++;

    int pages = 1;
    if (g_nav.chain >= 19) pages = 20;
    else if (g_nav.chain >= 14) pages = 10;
    else if (g_nav.chain >= 9) pages = 5;
    else if (g_nav.chain >= 4) pages = 2;
    StepPages(dir * pages);

    g_nav.lastPress = now;
    g_nav.lastDir = dir;

    g_nav.holding = true;
    g_nav.holdStart = now;
    g_nav.holdDir = dir;
    g_nav.holdPages = 0;
    SetTimer(g_hwnd, 3, 16, nullptr);
}

// 长按：200ms 后开始，2 秒内由 1 页/秒 线性加速到 20 页/秒（积分式推进）
void TickHold() {
    if (!g_hwnd) return;
    if (!g_nav.holding) {
        KillTimer(g_hwnd, 3);
        return;
    }
    uint64_t now = NowMs();
    uint64_t held = now - g_nav.holdStart;
    if (held < 200) return;
    double t = (double)(held - 200) / 1000.0;
    double pages = (t <= 2.0) ? (t + 19.0 * t * t / 4.0) : (21.0 + 20.0 * (t - 2.0));
    int whole = (int)std::floor(pages);
    if (whole > g_nav.holdPages) {
        StepPages(g_nav.holdDir * (whole - g_nav.holdPages));
        g_nav.holdPages = whole;
    }
}

void ApplyDarkFrame(HWND hwnd) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
    COLORREF border = theme::Primary;
    DwmSetWindowAttribute(hwnd, 34, &border, sizeof(border));
    COLORREF caption = theme::Bg;
    DwmSetWindowAttribute(hwnd, 35, &caption, sizeof(caption));
    COLORREF text = theme::Text;
    DwmSetWindowAttribute(hwnd, 36, &text, sizeof(text));
}

int HitTest(POINT pt) {
    if (PtInRect(&g_geom.btnSettings, pt)) return 1;
    if (PtInRect(&g_geom.btnTotal, pt)) return 2;
    if (PtInRect(&g_geom.date, pt)) return 3;
    return 0;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            ApplyDarkFrame(hwnd);
            CreateFonts(g_fonts, DpiOf(hwnd));
            ComputeGeom(hwnd);
            ApplyWindowSize(hwnd);
            SetTimer(hwnd, 1, 1000, nullptr);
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
            if (wParam == 1) {
                if (IsWindowVisible(hwnd)) InvalidateRect(hwnd, nullptr, FALSE);
            } else if (wParam == 3) {
                TickHold();
            }
            return 0;
        case WM_KEYDOWN: {
            if (lParam & (1u << 30)) return 0; // 系统自动重复交给自己的加速逻辑
            switch (wParam) {
                case VK_LEFT:
                case VK_UP:
                case VK_PRIOR: HandlePageKey(-1); return 0;
                case VK_RIGHT:
                case VK_DOWN:
                case VK_NEXT: HandlePageKey(1); return 0;
                case VK_HOME: GoToDay(0); return 0;
                case VK_END: StepPages(INT_MAX / 2); return 0;
                default: break;
            }
            break;
        }
        case WM_KEYUP:
            switch (wParam) {
                case VK_LEFT:
                case VK_UP:
                case VK_PRIOR:
                case VK_RIGHT:
                case VK_DOWN:
                case VK_NEXT: StopHold(); return 0;
                default: break;
            }
            break;
        case WM_KILLFOCUS:
            StopHold();
            g_nav.chain = 0;
            g_nav.lastPress = 0;
            return 0;
        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            StepPages(delta > 0 ? -1 : 1);
            return 0;
        }
        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            int h = HitTest(pt);
            if (h != g_hover) {
                g_hover = h;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, h ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            switch (HitTest(pt)) {
                case 1: app::OpenSettings(); return 0;
                case 2:
                    StepPages(-g_page);
                    return 0;
                case 3:
                    calendar::Open(hwnd, g_viewDay == 0 ? store::TodayKey() : g_viewDay);
                    return 0;
                default: break;
            }
            break;
        }
        case WM_DPICHANGED: {
            RECT* pr = (RECT*)lParam;
            SetWindowPos(hwnd, nullptr, pr->left, pr->top, pr->right - pr->left,
                         pr->bottom - pr->top, SWP_NOZORDER | SWP_NOACTIVATE);
            CreateFonts(g_fonts, DpiOf(hwnd));
            ComputeGeom(hwnd);
            ApplyWindowSize(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_DISPLAYCHANGE:
            ComputeGeom(hwnd);
            ApplyWindowSize(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_APP_ROLLOVER:
            OnDayRollover();
            return 0;
        case WM_CLOSE:
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            SaveWindowPos(hwnd);
            DestroyFonts(g_fonts);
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
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = APP_CLASS_MAIN;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = wc.hIcon;
    wc.style = CS_DBLCLKS;
    RegisterClassExW(&wc);
}

HWND Create(HINSTANCE inst) {
    g_page = 0;
    UpdateViewDay();
    g_geom.dpi = 96;
    g_geom.W = 1400;
    g_geom.H = 620;

    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, APP_CLASS_MAIN, APP_NAME,
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                CW_USEDEFAULT, CW_USEDEFAULT, g_geom.W, g_geom.H, nullptr,
                                nullptr, inst, nullptr);
    if (!hwnd) return nullptr;
    g_hwnd = hwnd;
    SetWindowTextW(hwnd, (std::wstring(APP_NAME) + L" v" + APP_VERSION).c_str());
    // 明确设置窗口图标（任务栏/Alt+Tab）
    HICON big = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 0, 0,
                                  LR_DEFAULTSIZE);
    HICON smallIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 16, 16, 0);
    if (big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (smallIcon) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)smallIcon);

    if (g_cfg.winX != INT_MIN && g_cfg.winY != INT_MIN) {
        SetWindowPos(hwnd, nullptr, g_cfg.winX, g_cfg.winY, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    } else {
        RECT wr, work;
        GetWindowRect(hwnd, &wr);
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        int w = wr.right - wr.left, h = wr.bottom - wr.top;
        SetWindowPos(hwnd, nullptr, work.left + (work.right - work.left - w) / 2,
                     work.top + (work.bottom - work.top - h) / 2, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    return hwnd;
}

void Navigate(int delta) {
    if (!g_hwnd || delta == 0) return;
    StepPages(delta);
}

void GoToDay(uint32_t dayKey) {
    if (!g_hwnd) return;
    if (dayKey == 0) {
        g_page = 0;
    } else {
        int diff = DayKeyDiff(store::TodayKey(), dayKey);
        if (diff < 0) diff = 0;
        g_page = 1 + diff;
    }
    if (g_page < 0) g_page = 0;
    UpdateViewDay();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void ResetFirstPage() {
    g_page = 0;
    UpdateViewDay();
    Repaint();
}

void Repaint() {
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

void Relayout() {
    if (!g_hwnd) return;
    ComputeGeom(g_hwnd);
    ApplyWindowSize(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void OnDayRollover() {
    g_page = 0;
    UpdateViewDay();
    Repaint();
}

uint32_t CurrentDayKey() { return g_viewDay; }
int CurrentPage() { return g_page; }
HWND Window() { return g_hwnd; }

RECT DateButtonScreenRect() {
    RECT r = {0, 0, 0, 0};
    if (!g_hwnd) return r;
    POINT tl = {g_geom.date.left, g_geom.date.bottom};
    ClientToScreen(g_hwnd, &tl);
    r.left = tl.x;
    r.top = tl.y;
    r.right = tl.x + 1;
    r.bottom = tl.y + 1;
    return r;
}

void ShowWindow_(bool show) {
    if (!g_hwnd) return;
    if (show) {
        // 需求：每次打开都回到第一页（总计）
        g_page = 0;
        UpdateViewDay();
        if (IsIconic(g_hwnd))
            ShowWindow(g_hwnd, SW_RESTORE);
        else
            ShowWindow(g_hwnd, SW_SHOW);
        ApplyDarkFrame(g_hwnd);
        SetForegroundWindow(g_hwnd);
        Repaint();
    } else {
        ShowWindow(g_hwnd, SW_HIDE);
    }
}

} // namespace ui
