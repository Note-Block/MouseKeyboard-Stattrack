#include "ui/ui.h"

#include "app/app.h"
#include "ui/calendar.h"
#include "ui/cursorheat.h"
#include "core/config.h"
#include "input/input.h"
#include "ui/layout.h"
#include "store/store.h"
#include "ui/theme.h"
#include "core/util.h"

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
    RECT heatPanel = {};   // 右侧 16:9 光标热力面板
    RECT btnHeat = {};     // 第一排键右侧的切换按钮
    RECT btnReset = {};    // 切换按钮左侧的重置按钮
    std::vector<RECT> keys;
};

HWND   g_hwnd = nullptr;
Fonts  g_fonts;
Geom   g_geom;
int    g_page = 0;      // 0=总计, 1=今天, 2=昨天 ...
uint32_t g_viewDay = 0; // 0=总计
int    g_hover = 0;     // 1=设置 2=总计 3=日期 4=热力切换按钮
bool   g_heatMove = false;   // false=点击 true=移动
double g_heatZoom = 1.0;
POINT  g_heatOffset = {0, 0};
bool   g_heatDrag = false;
POINT  g_heatDragStart = {0, 0};
POINT  g_heatOffsetStart = {0, 0};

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

std::wstring FmtPlainDouble(double v, int decimals) {
    if (!std::isfinite(v)) v = 0.0;
    wchar_t fmt[8];
    swprintf_s(fmt, L"%%.%df", decimals < 0 ? 0 : (decimals > 6 ? 6 : decimals));
    wchar_t raw[64];
    swprintf_s(raw, fmt, v);
    return raw;
}

// 小字自动单位：次数进入百位起标注「万次」
std::wstring FmtWanCi(uint64_t v) {
    if (v < 100) return L"";
    return FmtPlainDouble((double)v / 10000.0, 2) + L"万次";
}

// 小字自动单位：移动超过 10 米标注「公里」
std::wstring FmtKmCi(double meters) {
    if (meters <= 10.0) return L"";
    return FmtPlainDouble(meters / 1000.0, 2) + L"公里";
}

// ---------------- 布局 ----------------

constexpr double kBaseKey    = 64.0;  // 键帽边长基准
constexpr double kBasePanelH = 120.0; // 顶部信息栏高度基准
constexpr double kBasePad    = 18.0;  // 外边距基准
constexpr double kBaseGap    = 12.0;  // 信息栏与键盘间距基准
constexpr double kMinScale   = 0.5;   // 拖动缩小下限：50%
constexpr double kMaxScale   = 2.0;   // 拖动放大上限：200%

double g_userScale = 1.0;             // 用户缩放（1.0 = 默认大小，持久化）
bool   g_layoutReady = false;         // 创建期忽略 WM_SIZE，避免默认尺寸被改写

int GeomWidthAt(double s) {
    int pad = (int)lround(kBasePad * s);
    int key = std::max(8, (int)lround(kBaseKey * s));
    int gap = std::max(2, (int)lround(key * 0.13));
    int kbW = kbl::Cols * key + (kbl::Cols - 1) * gap;
    // 右侧 16:9 面板：高度 = 顶部信息栏 + 键盘
    int heatH = (int)lround(kBasePanelH * s) + (int)lround(kBaseGap * s) +
                kbl::Rows * key + (kbl::Rows - 1) * gap;
    int heatW = (int)lround(heatH * 16.0 / 9.0);
    int gapH = std::max(2, (int)lround(kBaseGap * s));
    return 2 * pad + kbW + gapH + heatW;
}

int GeomHeightAt(double s) {
    int pad = (int)lround(kBasePad * s);
    int key = std::max(8, (int)lround(kBaseKey * s));
    int gap = std::max(2, (int)lround(key * 0.13));
    return 2 * pad + (int)lround(kBasePanelH * s) + (int)lround(kBaseGap * s) +
           kbl::Rows * key + (kbl::Rows - 1) * gap;
}

// 当前显示器下允许的最大缩放（含 DPI 因子的 s），避免窗口超出屏幕
double FitScaleLimit(HWND hwnd) {
    HMONITOR mon = MonitorFromWindow(hwnd ? hwnd : GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return kMaxScale;
    double workW = std::max<int>(1, mi.rcWork.right - mi.rcWork.left);
    double workH = std::max<int>(1, mi.rcWork.bottom - mi.rcWork.top);
    double limW = workW * 0.98 / std::max(1, GeomWidthAt(1.0));
    double limH = workH * 0.96 / std::max(1, GeomHeightAt(1.0));
    return std::min(limW, limH);
}

void ComputeGeom(HWND hwnd) {
    UINT dpi = GetDpiForWindow(hwnd);
    if (dpi == 0) dpi = 96;
    double dpiScale = dpi / 96.0;

    // 目标缩放 = DPI × 用户缩放，再受显示器可用区域限制
    double s = dpiScale * g_userScale;
    double fit = FitScaleLimit(hwnd);
    if (s > fit) s = fit;
    if (s < dpiScale * kMinScale) s = dpiScale * kMinScale;

    Geom g;
    g.dpi = (int)dpi;
    g.s = s;
    g.pad = (int)lround(kBasePad * s);
    g.panelH = (int)lround(kBasePanelH * s);
    g.gapPanel = (int)lround(kBaseGap * s);
    g.key = std::max(8, (int)lround(kBaseKey * s));
    g.gap = std::max(2, (int)lround(g.key * 0.13));
    g.W = GeomWidthAt(s);
    g.H = GeomHeightAt(s);

    // 顶部信息栏宽度跟随键盘，不横跨右侧热力面板
    int kbRight = g.pad + kbl::Cols * g.key + (kbl::Cols - 1) * g.gap;
    g.panel = {g.pad, g.pad, kbRight, g.pad + g.panelH};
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

    // 右侧热力面板
    {
        int heatGap = g.gapPanel;
        int heatH = g.kb.bottom - g.panel.top;
        int heatW = (int)lround(heatH * 16.0 / 9.0);
        g.heatPanel = {g.kb.right + heatGap, g.panel.top, g.kb.right + heatGap + heatW, g.kb.bottom};
    }
    // 切换按钮：中心对齐「设置/总计」之间的空隙，高度居中于第一排键
    {
        int bh = g.btnTotal.bottom - g.btnTotal.top;
        int bw = g.btnTotal.right - g.btnSettings.left;   // 设置+空隙+总计
        int cx = (g.btnSettings.right + g.btnTotal.left) / 2;
        int x = cx - bw / 2;
        int y = g.kb.top + (g.key - bh) / 2;
        g.btnHeat = {x, y, x + bw, y + bh};
        // 重置按钮：切换按钮左侧，同高正方形
        int side = bh;
        int gap = std::max(2, g.gap);
        g.btnReset = {x - gap - side, y, x - gap, y + side};
    }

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
bool   g_syncingSize = false;         // 防止 WM_SIZE 里再次 SetWindowPos 造成递归

// 把窗口尺寸对齐到当前几何尺寸（差 1~2px 就补一下），
// 这样“设置保存”后重算布局时窗口不会跳一格
void EnsureWindowSizeMatches() {
    if (!g_hwnd || g_syncingSize) return;
    RECT rc = {0, 0, g_geom.W, g_geom.H};
    DWORD style = (DWORD)GetWindowLongPtrW(g_hwnd, GWL_STYLE);
    DWORD ex = (DWORD)GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE);
    AdjustWindowRectExForDpi(&rc, style, FALSE, ex, g_geom.dpi);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    RECT wr = {};
    GetWindowRect(g_hwnd, &wr);
    if (std::abs((wr.right - wr.left) - w) <= 2 && std::abs((wr.bottom - wr.top) - h) <= 2) return;
    g_syncingSize = true;
    SetWindowPos(g_hwnd, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    g_syncingSize = false;
}

int    g_fontDpi = 0;   // 当前字体对应的有效 DPI（DPI × 用户缩放）

// 字体按“有效缩放”创建：窗口缩小时字号一起变小，
// 否则文字会撑破格子、按键次数被裁掉
void EnsureFonts() {
    int fdpi = (int)lround(96.0 * g_geom.s);
    fdpi = std::clamp(fdpi, 48, 480);
    if (fdpi == g_fontDpi) return;
    CreateFonts(g_fonts, fdpi);
    g_fontDpi = fdpi;
}

void ApplyWindowSize(HWND hwnd) {
    RECT rc = {0, 0, g_geom.W, g_geom.H};
    DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
    DWORD ex = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    AdjustWindowRectExForDpi(&rc, style, FALSE, ex, g_geom.dpi);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    // 已经差不多大就不动，避免“设置保存”时因为 1~2px 取整而跳一下
    RECT wr = {};
    GetWindowRect(hwnd, &wr);
    if (std::abs((wr.right - wr.left) - w) <= 3 && std::abs((wr.bottom - wr.top) - h) <= 3) return;
    SetWindowPos(hwnd, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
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
    DrawValueCell(dc, g.cellA, L"键盘敲击", FmtPlainU64(c.keys) + L" 次", FmtWanCi(c.keys),
                  g_fonts.big);
    VLineC(dc, g.panel.top + (int)lround(10 * g.s), g.panel.bottom - (int)lround(10 * g.s),
           g.cellA.right, theme::Mix(theme::PanelBg, theme::Border, 0.30));

    // ----- 第二格：鼠标移动 -----
    DrawValueCell(dc, g.cellB, L"鼠标移动", FmtPlainDouble(c.moveM, 2) + L" 米", FmtKmCi(c.moveM),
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
        DrawValueCell(dc, g.grid[it.r][it.c], it.label, FmtPlainU64(it.v) + L" 次", FmtWanCi(it.v),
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
        // 键帽上的键名与计数都用字体色；若与键帽填充太接近则自动翻转亮度
        COLORREF labelColor = theme::OnKeycap(fill);
        COLORREF countColor = theme::OnKeycap(fill);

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

        // 次数文字的行高门槛按缩放走，否则窗口一小就被判定为“放不下”而整片消失
        if (h >= (int)lround(34 * g_geom.s)) {
            RECT cr = {rc.left + 2, rc.bottom - (int)lround(h * 0.38) - 2, rc.right - 2,
                       rc.bottom - 2};
            DrawTextC(dc, std::to_wstring(cnt), cr, g_fonts.keyCount, countColor,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }
}

void DrawHeatToggle(HDC dc) {
    const Geom& g = g_geom;
    // 重置按钮（↻）
    {
        bool rh = (g_hover == 5);
        FillRectC(dc, g.btnReset, rh ? theme::Mix(theme::Bg, theme::Primary, 0.85)
                                     : theme::Mix(theme::Bg, theme::Primary, 0.45));
        FrameRectC(dc, g.btnReset, rh ? theme::Text : theme::Border, 1);
        DrawTextC(dc, L"↻", g.btnReset, g_fonts.stat, rh ? theme::Text : theme::TextDim,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    bool hover = (g_hover == 4);
    FillRectC(dc, g.btnHeat, hover ? theme::Mix(theme::Bg, theme::Primary, 0.85)
                                   : theme::Mix(theme::Bg, theme::Primary, 0.45));
    FrameRectC(dc, g.btnHeat, hover ? theme::Text : theme::Border, 1);
    const std::wstring label = g_heatMove ? L"光标热力图:移动" : L"光标热力图:点击";
    DrawTextC(dc, label, g.btnHeat, g_fonts.label, hover ? theme::Text : theme::TextDim,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

void PaintHeatPanel(HDC dc) {
    const Geom& g = g_geom;
    RECT inner = g.heatPanel;
    InflateRect(&inner, -1, -1);
    cursorheat::Params cp;
    cp.dayKey = g_viewDay;
    cp.move = g_heatMove;
    cp.range = g_cfg.cursorRange;
    cp.hardness = g_cfg.cursorHardness;
    cp.mode = g_cfg.cursorColorMode;
    cursorheat::Paint(dc, inner, cp, g_heatZoom, g_heatOffset);
    FrameRectC(dc, g.heatPanel, theme::Border, 1);
    DrawHeatToggle(dc);
}

void PaintAll(HDC dc) {
    FillRectC(dc, {0, 0, g_geom.W, g_geom.H}, theme::Bg);
    PaintPanel(dc);
    DrawKeyboard(dc);
    PaintHeatPanel(dc);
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
    if (PtInRect(&g_geom.btnHeat, pt)) return 4;
    if (PtInRect(&g_geom.btnReset, pt)) return 5;
    return 0;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            ApplyDarkFrame(hwnd);
            ComputeGeom(hwnd);
            EnsureFonts();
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
        case WM_APP_CURSOR_READY:
            if (IsWindowVisible(hwnd)) InvalidateRect(hwnd, nullptr, FALSE);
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
            POINT sp = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &sp);
            if (PtInRect(&g_geom.heatPanel, sp)) {
                double f = (GET_WHEEL_DELTA_WPARAM(wParam) > 0) ? 1.15 : 1.0 / 1.15;
                g_heatZoom = std::clamp(g_heatZoom * f, 0.25, 8.0);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            StepPages(delta > 0 ? -1 : 1);
            return 0;
        }
        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (g_heatDrag) {
                g_heatOffset.x = g_heatOffsetStart.x + (pt.x - g_heatDragStart.x);
                g_heatOffset.y = g_heatOffsetStart.y + (pt.y - g_heatDragStart.y);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            int h = HitTest(pt);
            bool overPanel = PtInRect(&g_geom.heatPanel, pt) != FALSE;
            if (h != g_hover) {
                g_hover = h;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, (h || overPanel) ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_geom.heatPanel, pt) && !PtInRect(&g_geom.btnHeat, pt)) {
                g_heatDrag = true;
                g_heatDragStart = pt;
                g_heatOffsetStart = g_heatOffset;
                SetCapture(hwnd);
                return 0;
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (g_heatDrag) {
                g_heatDrag = false;
                ReleaseCapture();
                return 0;
            }
            switch (HitTest(pt)) {
                case 1: app::OpenSettings(); return 0;
                case 2:
                    StepPages(-g_page);
                    return 0;
                case 3:
                    calendar::Open(hwnd, g_viewDay == 0 ? store::TodayKey() : g_viewDay);
                    return 0;
                case 4:
                    g_heatMove = !g_heatMove;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                case 5:
                    g_heatZoom = 1.0;
                    g_heatOffset = {0, 0};
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                default: break;
            }
            break;
        }
        case WM_DPICHANGED: {
            RECT* pr = (RECT*)lParam;
            // 只接受系统建议的位置，尺寸按“保持用户缩放”重算，避免跨屏时突然变大变小
            SetWindowPos(hwnd, nullptr, pr->left, pr->top, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            ComputeGeom(hwnd);
            EnsureFonts();
            ApplyWindowSize(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            // 最小尺寸 = 50% 缩放
            auto* mmi = (MINMAXINFO*)lParam;
            UINT dpi = GetDpiForWindow(hwnd);
            if (dpi == 0) dpi = 96;
            DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
            DWORD exs = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            RECT fr = {0, 0, 100, 100};
            AdjustWindowRectExForDpi(&fr, style, FALSE, exs, dpi);
            int extraW = (fr.right - fr.left) - 100;
            int extraH = (fr.bottom - fr.top) - 100;
            double s = (dpi / 96.0) * kMinScale;
            mmi->ptMinTrackSize.x = GeomWidthAt(s) + extraW;
            mmi->ptMinTrackSize.y = GeomHeightAt(s) + extraH;
            return 0;
        }
        case WM_SIZE: {
            if (wParam == SIZE_MINIMIZED) return 0;
            if (!g_layoutReady) return 0;
            int cw = (int)LOWORD(lParam);
            UINT dpi = GetDpiForWindow(hwnd);
            if (dpi == 0) dpi = 96;
            if (cw > 100) {
                double want = cw / (double)std::max(1, GeomWidthAt(1.0)) / (dpi / 96.0);
                g_userScale = std::clamp(want, kMinScale, kMaxScale);
                g_cfg.winScale = (int)lround(g_userScale * 100.0);
                ComputeGeom(hwnd);
                EnsureFonts();
            }
            EnsureWindowSizeMatches();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_SIZING: {
            // 拖边框：按宽度换算缩放并保持比例，高度由布局决定
            RECT* pr = (RECT*)lParam;
            UINT dpi = GetDpiForWindow(hwnd);
            if (dpi == 0) dpi = 96;
            DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
            DWORD exs = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            RECT fr = {0, 0, 100, 100};
            AdjustWindowRectExForDpi(&fr, style, FALSE, exs, dpi);
            int extraW = (fr.right - fr.left) - 100;
            int extraH = (fr.bottom - fr.top) - 100;

            int clientW = (pr->right - pr->left) - extraW;
            double want = clientW / (double)std::max(1, GeomWidthAt(1.0)) / (dpi / 96.0);
            g_userScale = std::clamp(want, kMinScale, kMaxScale);
            ComputeGeom(hwnd);
            EnsureFonts();

            int w = g_geom.W + extraW;
            int h = g_geom.H + extraH;
            bool fromLeft = (wParam == WMSZ_LEFT || wParam == WMSZ_TOPLEFT ||
                             wParam == WMSZ_BOTTOMLEFT);
            bool fromTop = (wParam == WMSZ_TOP || wParam == WMSZ_TOPLEFT ||
                            wParam == WMSZ_TOPRIGHT);
            if (fromLeft)
                pr->left = pr->right - w;
            else
                pr->right = pr->left + w;
            if (fromTop)
                pr->top = pr->bottom - h;
            else
                pr->bottom = pr->top + h;
            InvalidateRect(hwnd, nullptr, FALSE);
            return TRUE;
        }
        case WM_EXITSIZEMOVE:
            // 拖动结束：把位置和缩放写回配置
            g_cfg.winScale = (int)lround(g_userScale * 100.0);
            SaveWindowPos(hwnd);
            SaveSettings();
            return 0;
        case WM_DISPLAYCHANGE:
            ComputeGeom(hwnd);
            EnsureFonts();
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
            g_cfg.winScale = (int)lround(g_userScale * 100.0);
            SaveWindowPos(hwnd);
            DestroyFonts(g_fonts);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

// 配色变化后立刻把标题栏/边框颜色刷上去（否则要重启才生效）
void RefreshFrameTheme() {
    if (!g_hwnd) return;
    ApplyDarkFrame(g_hwnd);
    // DWM 属性改了之后还要让非客户区重画一遍
    SetWindowPos(g_hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    RedrawWindow(g_hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
}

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
    g_userScale = std::clamp(g_cfg.winScale / 100.0, kMinScale, kMaxScale);
    g_geom.dpi = 96;
    g_geom.W = 1400;
    g_geom.H = 620;

    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, APP_CLASS_MAIN, APP_NAME,
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME,
                                CW_USEDEFAULT, CW_USEDEFAULT, g_geom.W, g_geom.H, nullptr,
                                nullptr, inst, nullptr);
    if (!hwnd) return nullptr;
    g_hwnd = hwnd;
    SetWindowTextW(hwnd, APP_TITLE);

    g_layoutReady = true;
    // 恢复上次位置；但坐标必须是“屏幕上真正可见”的，否则居中（防止旧版把最小化坐标存进来）
    bool placed = false;
    if (g_cfg.winX != INT_MIN && g_cfg.winY != INT_MIN && g_cfg.winX > -30000 &&
        g_cfg.winY > -30000) {
        RECT want = {g_cfg.winX, g_cfg.winY, g_cfg.winX + g_geom.W, g_cfg.winY + g_geom.H};
        if (IsRectMostlyOnScreen(want)) {
            SetWindowPos(hwnd, nullptr, g_cfg.winX, g_cfg.winY, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            placed = true;
        }
    }
    if (!placed) CenterOnScreen();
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
    EnsureFonts();
    ApplyWindowSize(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void SetUserScale(double s) {
    g_userScale = std::clamp(s, kMinScale, kMaxScale);
    g_cfg.winScale = (int)lround(g_userScale * 100.0);
    if (!g_hwnd) return;
    ComputeGeom(g_hwnd);
    EnsureFonts();
    ApplyWindowSize(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

double UserScale() { return g_userScale; }

void OnDayRollover() {
    g_page = 0;
    UpdateViewDay();
    Repaint();
}

uint32_t CurrentDayKey() { return g_viewDay; }
int CurrentPage() { return g_page; }
HWND Window() { return g_hwnd; }

// 顶部详细信息面板的屏幕矩形（日历用它来对齐左上角）
RECT PanelScreenRect() {
    RECT r = {0, 0, 0, 0};
    if (!g_hwnd) return r;
    POINT tl = {g_geom.panel.left, g_geom.panel.top};
    POINT br = {g_geom.panel.right, g_geom.panel.bottom};
    ClientToScreen(g_hwnd, &tl);
    ClientToScreen(g_hwnd, &br);
    r.left = tl.x;
    r.top = tl.y;
    r.right = br.x;
    r.bottom = br.y;
    return r;
}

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

void CenterOnScreen() {
    if (!g_hwnd) return;
    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0);
    }
    RECT wr{};
    GetWindowRect(g_hwnd, &wr);
    int w = wr.right - wr.left, h = wr.bottom - wr.top;
    int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2;
    int y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2;
    SetWindowPos(g_hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void ShowWindow_(bool show) {
    if (!g_hwnd) return;
    if (show) {
        // 需求：每次打开都回到第一页（总计）
        g_page = 0;
        UpdateViewDay();
        g_heatZoom = 1.0;
        g_heatOffset = {0, 0};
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
