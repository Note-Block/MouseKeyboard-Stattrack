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
    RECT stats = {};
    RECT kb = {};
    std::vector<RECT> keys;
};

HWND   g_hwnd = nullptr;
Fonts  g_fonts;
Geom   g_geom;
int    g_page = 0;   // 0=总计, 1=今天, 2=昨天 ...
uint32_t g_viewDay = 0; // 0=总计

// 翻页加速状态
struct NavState {
    std::vector<uint64_t> presses; // 最近的离散按键时刻
    uint64_t rateStart = 0;        // 达到 6 次/秒 的起始时刻
    bool     holding = false;
    uint64_t holdStart = 0;
    uint64_t lastAuto = 0;
    int      holdDir = 0;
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

// ---------------- 布局 ----------------
void ComputeGeom(HWND hwnd) {
    Geom g;
    UINT dpi = GetDpiForWindow(hwnd);
    if (dpi == 0) dpi = 96;
    g.dpi = (int)dpi;
    g.s = dpi / 96.0;
    g.pad = (int)lround(18 * g.s);
    g.panelH = (int)lround(104 * g.s);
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
    int dateW = (int)lround(236 * g.s);
    g.date = {g.panel.left + 2, g.panel.top + 2, g.panel.left + dateW, g.panel.bottom - 2};
    g.stats = {g.date.right + (int)lround(20 * g.s), g.panel.top + 2, g.panel.right - 2,
               g.panel.bottom - 2};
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
void DrawChip(HDC dc, const RECT& r, const std::wstring& label, const std::wstring& value,
              COLORREF valueColor = theme::Text) {
    int h = r.bottom - r.top;
    int labelH = (int)lround(18 * g_geom.s);
    int valueH = (int)lround(26 * g_geom.s);
    int top = r.top + (h - (labelH + valueH)) / 2;
    RECT lr = {r.left, top, r.right, top + labelH};
    DrawTextLeft(dc, label, lr, g_fonts.label, theme::TextDim);
    RECT vr = {r.left, top + labelH - (int)lround(2 * g_geom.s), r.right, top + labelH + valueH};
    DrawTextLeft(dc, value, vr, g_fonts.stat, valueColor);
}

void PaintPanel(HDC dc) {
    const Geom& g = g_geom;
    FillRectC(dc, g.panel, theme::PanelBg);
    FrameRectC(dc, g.panel, theme::Border, 1);

    Counts c;
    store::GetDay(g_viewDay, c);

    // ----- 左上角：总计 / 日期 -----
    std::wstring title = g_viewDay == 0 ? L"总计" : FmtDate(g_viewDay);
    RECT tr = {g.date.left + (int)lround(14 * g.s), g.date.top + (int)lround(10 * g.s),
               g.date.right, g.date.top + (int)lround(52 * g.s)};
    DrawTextLeft(dc, title, tr, g_fonts.title, theme::Text);

    std::wstring sub;
    if (g_viewDay == 0) {
        sub = L"共 " + FmtU64((uint64_t)store::DayCount()) + L" 天记录";
    } else {
        int y, m, d;
        SplitDayKey(g_viewDay, y, m, d);
        sub = FmtWeekdayCn(WeekdayMon(y, m, d));
        sub += L" · 第 " + std::to_wstring(g_page + 1) + L" 页";
    }
    if (input::Status().activeMode == 1) sub += L" · 数位板";
    RECT sr = {g.date.left + (int)lround(14 * g.s), g.date.top + (int)lround(56 * g.s),
               g.date.right - (int)lround(6 * g.s), g.date.bottom - (int)lround(4 * g.s)};
    DrawTextLeft(dc, sub, sr, g_fonts.label, theme::TextDim);

    // 日期块右侧竖线
    VLineC(dc, g.panel.top + (int)lround(14 * g.s), g.panel.bottom - (int)lround(14 * g.s),
           g.date.right, theme::Mix(theme::PanelBg, theme::Border, 0.35));

    // ----- 统计：一行 9 项，鼠标与数位板合并 -----
    RECT st = g.stats;
    struct Item { const wchar_t* label; std::wstring value; };
    Item items[9] = {
        {L"移动距离", FmtDist(c.moveM, 2) + L" m"},
        {L"键盘敲击", FmtU64(c.keys) + L" 次"},
        {L"左键", FmtU64(c.lb) + L" 次"},
        {L"右键", FmtU64(c.rb) + L" 次"},
        {L"中键", FmtU64(c.mb) + L" 次"},
        {L"后退", FmtU64(c.back) + L" 次"},
        {L"前进", FmtU64(c.forward) + L" 次"},
        {L"滚轮上", FmtU64(c.wUp) + L" 次"},
        {L"滚轮下", FmtU64(c.wDn) + L" 次"},
    };
    int w = (st.right - st.left) / 9;
    int cy0 = st.top + (int)lround(8 * g.s);
    int cy1 = st.bottom - (int)lround(8 * g.s);
    for (int i = 0; i < 9; ++i) {
        RECT cr = {st.left + i * w, cy0, st.left + (i + 1) * w, cy1};
        if (i > 0)
            VLineC(dc, cr.top + (int)lround(2 * g.s), cr.bottom - (int)lround(2 * g.s), cr.left,
                   theme::Mix(theme::PanelBg, theme::Border, 0.22));
        DrawChip(dc, cr, items[i].label, items[i].value);
    }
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
        // 高热键用更亮的灰边框强调，低热键保持暗灰
        COLORREF keyBorder = t > 0.62 ? theme::Border : theme::KeyBorder;
        FrameRectC(dc, rc, keyBorder, 1);
        COLORREF labelColor = theme::OnFill(fill);
        COLORREF countColor = cnt ? theme::OnFillDim(fill) : theme::TextFaint;

        int h = rc.bottom - rc.top;
        int w = rc.right - rc.left;
        int labelH = (int)lround(h * 0.52);
        RECT lr = {rc.left + 2, rc.top + 2, rc.right - 2, rc.top + 2 + labelH};
        const wchar_t* label = k.label;

        // 文字过宽时换小字号
        HFONT font = g_fonts.key;
        SIZE sz = {};
        HDC ref = dc;
        HGDIOBJ old = SelectObject(ref, g_fonts.key);
        GetTextExtentPoint32W(ref, label, (int)wcslen(label), &sz);
        SelectObject(ref, old);
        if (sz.cx > w - 6) {
            font = g_fonts.keySm;
            old = SelectObject(ref, g_fonts.keySm);
            GetTextExtentPoint32W(ref, label, (int)wcslen(label), &sz);
            SelectObject(ref, old);
        }
        DrawTextC(dc, label, lr, font, labelColor,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

        if (h >= 34) {
            RECT cr = {rc.left + 2, rc.bottom - (int)lround(h * 0.38) - 2, rc.right - 2,
                       rc.bottom - 2};
            std::wstring num = std::to_wstring(cnt);
            DrawTextC(dc, num, cr, g_fonts.keyCount, countColor,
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

// ---------------- 翻页（带长按 / 连按加速，两端停住） ----------------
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
    if (g_hwnd) KillTimer(g_hwnd, 3);
}

// 离散按键：1 秒内 6 次持续 1 秒后，每次翻 2 页并在 2 秒内加到 5 页
void HandlePageKey(int dir) {
    uint64_t now = NowMs();
    auto& ps = g_nav.presses;
    ps.erase(std::remove_if(ps.begin(), ps.end(),
                            [now](uint64_t t) { return now - t > 1500; }),
             ps.end());
    ps.push_back(now);
    int recent = 0;
    for (uint64_t t : ps)
        if (now - t <= 1000) ++recent;
    if (recent >= 6) {
        if (!g_nav.rateStart) g_nav.rateStart = now;
    } else {
        g_nav.rateStart = 0;
    }
    int pages = 1;
    if (g_nav.rateStart && now - g_nav.rateStart >= 1000) {
        double t = std::min(1.0, (now - g_nav.rateStart - 1000) / 2000.0);
        pages = 2 + (int)lround(3.0 * t); // 2 → 5
    }
    StepPages(dir * pages);

    g_nav.holding = true;
    g_nav.holdStart = now;
    g_nav.lastAuto = now;
    g_nav.holdDir = dir;
    SetTimer(g_hwnd, 3, 16, nullptr);
}

// 长按：200ms 后开始连翻，4 页/秒起步，2 秒内加速到 10 页/秒
void TickHold() {
    if (!g_hwnd) return;
    if (!g_nav.holding) {
        KillTimer(g_hwnd, 3);
        return;
    }
    uint64_t now = NowMs();
    if (!g_nav.presses.empty() && now - g_nav.presses.back() > 600) {
        g_nav.rateStart = 0;
        g_nav.presses.clear();
    }
    uint64_t held = now - g_nav.holdStart;
    if (held < 200) return;
    double t = std::min(1.0, (held - 200) / 2000.0);
    double rate = 4.0 + 6.0 * t; // 4 → 10 页/秒
    uint64_t interval = (uint64_t)(1000.0 / rate);
    if (now - g_nav.lastAuto >= interval) {
        g_nav.lastAuto = now;
        StepPages(g_nav.holdDir);
    }
}

void ApplyDarkFrame(HWND hwnd) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    COLORREF border = theme::Primary;
    DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof(border));
    COLORREF caption = theme::Bg;
    DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof(caption));
    COLORREF text = theme::Text;
    DwmSetWindowAttribute(hwnd, 36 /*DWMWA_TEXT_COLOR*/, &text, sizeof(text));
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            ApplyDarkFrame(hwnd);
            UINT dpi = GetDpiForWindow(hwnd);
            CreateFonts(g_fonts, (int)(dpi ? dpi : 96));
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
            // 屏蔽系统自动重复：长按节奏由 TickHold 控制
            if (lParam & (1u << 30)) return 0;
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
            g_nav.rateStart = 0;
            g_nav.presses.clear();
            return 0;
        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            StepPages(delta > 0 ? -1 : 1);
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_geom.date, pt)) {
                calendar::Open(hwnd, g_viewDay == 0 ? store::TodayKey() : g_viewDay);
                return 0;
            }
            break;
        }
        case WM_SETCURSOR: {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (PtInRect(&g_geom.date, pt)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;
        }
        case WM_DPICHANGED: {
            RECT* pr = (RECT*)lParam;
            SetWindowPos(hwnd, nullptr, pr->left, pr->top, pr->right - pr->left,
                         pr->bottom - pr->top, SWP_NOZORDER | SWP_NOACTIVATE);
            UINT dpi = GetDpiForWindow(hwnd);
            CreateFonts(g_fonts, (int)(dpi ? dpi : 96));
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
    wc.hIcon = LoadIconW(inst, L"IDI_APP");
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

    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, APP_CLASS_MAIN, APP_NAME,
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, x, y,
                                g_geom.W, g_geom.H, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return nullptr;
    g_hwnd = hwnd;
    SetWindowTextW(hwnd, (std::wstring(APP_NAME) + L" v" + APP_VERSION).c_str());

    // 位置：优先使用上次位置，否则在主屏居中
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
    int maxPage = MaxPage();
    int page = std::clamp(g_page + delta, 0, maxPage);
    g_page = page;
    UpdateViewDay();
    InvalidateRect(g_hwnd, nullptr, FALSE);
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
HWND Window() { return g_hwnd; }
int CurrentPage() { return g_page; }

void ShowWindow_(bool show) {
    if (!g_hwnd) return;
    if (show) {
        // 需求：每次打开都回到第一页（总计）
        g_page = 0;
        UpdateViewDay();
        ShowWindow(g_hwnd, SW_SHOW);
        ApplyDarkFrame(g_hwnd);
        SetForegroundWindow(g_hwnd);
        Repaint();
    } else {
        ShowWindow(g_hwnd, SW_HIDE);
    }
}

} // namespace ui
