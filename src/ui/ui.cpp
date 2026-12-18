#include "ui/ui.h"

#include "app/app.h"
#include "ui/calendar.h"
#include "ui/cursorheat.h"
#include "core/config.h"
#include "input/input.h"
#include "ui/layout.h"
#include "store/store.h"
#include "store/cursor.h"
#include "ui/theme.h"
#include "ui/panelayout.h"
#include "core/util.h"

#include <cmath>
#include <cstring>
#include <deque>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "msimg32.lib")

namespace ui {
namespace {

struct ModGeom {
    int type = 0, variant = 0, index = -1;
    RECT rect = {};
    double sx = 1.0, sy = 1.0;      // 屏幕像素 / 逻辑单位
    const Fonts* fonts = nullptr;
    // 按键数据
    RECT date = {}, cellA = {}, cellB = {}, cellC = {};
    RECT grid[2][5] = {};
    RECT btnSettings = {}, btnTotal = {};
    // 键盘
    std::vector<RECT> keys;
    RECT btnHeat = {}, btnKbReset = {};
    // 鼠标热力
    RECT heat = {};
    RECT btnMouseReset = {};
};

enum {
    kPartNone = 0,
    kPartSettings = 1,
    kPartTotal = 2,
    kPartDate = 3,
    kPartHeatToggle = 4,
    kPartKbReset = 5,
    kPartMouseReset = 6,
    kPartHeat = 7,
};

struct Hit { int mod = -1; int part = kPartNone; };

struct Geom {
    int dpi = 96;
    double s = 1.0;
    int W = 1400, H = 620;
    std::vector<ModGeom> mods;
};

HWND   g_hwnd = nullptr;
Geom   g_geom;
int    g_page = 0;      // 0=总计, 1=今天, 2=昨天 ...
uint32_t g_viewDay = 0; // 0=总计
int    g_hoverMod = -1;
int    g_hoverPart = kPartNone;
bool   g_heatMove = false;   // false=点击 true=移动
int    g_dragMod = -1;       // 正在拖拽平移的热力图元素
POINT  g_heatDragStart = {0, 0};
double g_dragOffX0 = 0.0, g_dragOffY0 = 0.0;
static double QpcMs() {
    static LARGE_INTEGER f = {};
    if (f.QuadPart == 0) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

uint64_t g_drawnFp = 0;        // 上一次绘制完成时的数据指纹
double   g_lastPaintStart = 0; // 上一次绘制开始时间（QPC ms）
POINT  g_mouseClient = {-100000, -100000};   // 鼠标在当前客户区的位置（离开窗口时置远）
bool   g_nearReset = false;                  // 鼠标是否在任一重置按钮的渐显半径内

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

constexpr double kMinScale   = 0.5;   // 拖动缩小下限：50%
constexpr double kMaxScale   = 2.0;   // 拖动放大上限：200%

double g_userScale = 1.0;             // 用户缩放（1.0 = 默认大小，持久化）
bool   g_layoutReady = false;         // 创建期忽略 WM_SIZE，避免默认尺寸被改写

int GeomWidthAt(double s) {
    const auto b = panelayout::ContentBox();
    return std::max(1, (int)lround((b.right - b.left) * s));
}

int GeomHeightAt(double s) {
    const auto b = panelayout::ContentBox();
    return std::max(1, (int)lround((b.bottom - b.top) * s));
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

// 字体缓存：每个元素按自己的缩放创建字体
struct FontEntry {
    int fdpi = 0;
    Fonts fonts;
};
std::deque<FontEntry> g_fontCache;

const Fonts& FontsAt(double scale) {
    int fdpi = (int)lround(96.0 * scale);
    fdpi = std::clamp(fdpi, 24, 720);
    for (const auto& e : g_fontCache)
        if (e.fdpi == fdpi) return e.fonts;
    if (g_fontCache.size() >= 12) {
        for (auto& e : g_fontCache) DestroyFonts(e.fonts);
        g_fontCache.clear();
    }
    FontEntry e;
    e.fdpi = fdpi;
    CreateFonts(e.fonts, fdpi);
    g_fontCache.push_back(std::move(e));
    return g_fontCache.back().fonts;
}

bool HoverAt(const ModGeom& mg, int part) {
    return mg.index >= 0 && mg.index == g_hoverMod && g_hoverPart == part;
}

constexpr BYTE   kResetAlphaMin = 26;    // 常态 10% 不透明度
constexpr BYTE   kResetAlphaMax = 204;   // 靠近按钮 80% 不透明度
constexpr double kResetRStart = 200.0;   // 开始提亮的半径（逻辑像素）
constexpr double kResetRFull = 20.0;     // 到达 80% 的半径（逻辑像素）

// 鼠标到重置按钮中心的距离，随元素缩放
double ResetButtonDistance(const ModGeom& mg, const POINT& pt) {
    const double sc = std::max(0.01, std::min(mg.sx, mg.sy));
    const double cx = (mg.btnMouseReset.left + mg.btnMouseReset.right) * 0.5;
    const double cy = (mg.btnMouseReset.top + mg.btnMouseReset.bottom) * 0.5;
    const double dx = pt.x - cx, dy = pt.y - cy;
    return std::sqrt(dx * dx + dy * dy) / sc;
}

BYTE ResetButtonAlpha(const ModGeom& mg) {
    if (mg.index < 0) return kResetAlphaMin;   // 布局管理器里的预览
    const double d = ResetButtonDistance(mg, g_mouseClient);
    if (d >= kResetRStart) return kResetAlphaMin;
    if (d <= kResetRFull) return kResetAlphaMax;
    const double t = (kResetRStart - d) / (kResetRStart - kResetRFull);
    return (BYTE)lround(kResetAlphaMin + (kResetAlphaMax - kResetAlphaMin) * t);
}

bool MouseNearReset(const POINT& pt) {
    for (const ModGeom& mg : g_geom.mods) {
        if (mg.type != panelayout::kMouse || mg.variant == panelayout::kMouseSwitch) continue;
        if (mg.btnMouseReset.right <= mg.btnMouseReset.left) continue;
        if (ResetButtonDistance(mg, pt) < kResetRStart) return true;
    }
    return false;
}

void BuildModGeom(ModGeom& mg, int type, int variant, const RECT& rect, int index) {
    mg = ModGeom{};
    mg.type = type;
    mg.variant = variant;
    mg.index = index;
    mg.rect = rect;
    double bw = 0, bh = 0;
    panelayout::BaseSize(type, bw, bh);
    mg.sx = bw > 0 ? (double)(rect.right - rect.left) / bw : 1.0;
    mg.sy = bh > 0 ? (double)(rect.bottom - rect.top) / bh : 1.0;
    if (type == panelayout::kData) {
        const double ex = mg.sx, ey = mg.sy;
        mg.fonts = &FontsAt(std::min(ex, ey));
        const RECT& R = rect;
        const int dateW = (int)lround(232.0 * ex);
        mg.date = {R.left + 2, R.top + 2, R.left + dateW, R.bottom - 2};
        const int panelW = (R.right - R.left) - dateW;
        const int aW = (int)lround(panelW * 0.17);
        const int bW = (int)lround(panelW * 0.21);
        mg.cellA = {mg.date.right, R.top, mg.date.right + aW, R.bottom};
        mg.cellB = {mg.cellA.right, R.top, mg.cellA.right + bW, R.bottom};
        mg.cellC = {mg.cellB.right, R.top, R.right, R.bottom};
        const int cw = (mg.cellC.right - mg.cellC.left) / 4;
        const int rh = (mg.cellC.bottom - mg.cellC.top) / 2;
        for (int r = 0; r < 2; ++r)
            for (int c = 0; c < 4; ++c)
                mg.grid[r][c] = {mg.cellC.left + c * cw, mg.cellC.top + r * rh,
                                 mg.cellC.left + (c + 1) * cw, mg.cellC.top + (r + 1) * rh};
        const RECT& area = mg.grid[0][3];
        const int gap = (int)lround(6 * ex);
        const int btnW = (area.right - area.left - 3 * gap) / 2;
        const int btnH = std::min<int>((int)lround(32 * ey),
                                       (int)(area.bottom - area.top) - (int)lround(10 * ey));
        const int cy = (area.top + area.bottom) / 2;
        mg.btnSettings = {area.left + gap, cy - btnH / 2, area.left + gap + btnW, cy + btnH / 2};
        mg.btnTotal = {area.right - gap - btnW, cy - btnH / 2, area.right - gap, cy + btnH / 2};
        return;
    }
    if (type == panelayout::kKeyboard) {
        mg.fonts = &FontsAt(mg.sx);
        const double ux = mg.sx, uy = mg.sy;
        const auto& keys = kbl::Keys();
        mg.keys.reserve(keys.size());
        for (const auto& k : keys) {
            RECT rc;
            rc.left = rect.left + (int)lround(k.x * (64.0 + 8.0) * ux);
            rc.top = rect.top + (int)lround(k.y * (64.0 + 8.0) * uy);
            rc.right = rc.left + (int)lround((k.w * 64.0 + (k.w - 1) * 8.0) * ux);
            rc.bottom = rc.top + (int)lround((k.h * 64.0 + (k.h - 1) * 8.0) * uy);
            mg.keys.push_back(rc);
        }
        if (variant == panelayout::kKbWithToggle) {
            const int btnH = (int)lround(32 * ux);
            const int btnW = (int)lround(207 * ux);
            const int gap = (int)lround(6 * ux);
            const int inset = (int)lround(8 * ux);
            const int top = rect.top + (int)lround(16 * ux);
            mg.btnHeat = {rect.right - inset - btnW, top, rect.right - inset, top + btnH};
            mg.btnKbReset = {mg.btnHeat.left - gap - btnH, top, mg.btnHeat.left - gap, top + btnH};
        }
        return;
    }
    // 鼠标热力图
    mg.fonts = &FontsAt(std::min(mg.sx, mg.sy));
    mg.heat = rect;
    InflateRect(&mg.heat, -1, -1);
    if (variant != panelayout::kMouseSwitch) {
        const double sc = std::min(mg.sx, mg.sy);
        const int side = (int)lround(32 * sc);
        const int inset = (int)lround(8 * sc);
        mg.btnMouseReset = {rect.left + inset, rect.top + inset,
                            rect.left + inset + side, rect.top + inset + side};
    }
}

void ComputeGeom(HWND hwnd) {
    UINT dpi = GetDpiForWindow(hwnd);
    if (dpi == 0) dpi = 96;
    const double dpiScale = dpi / 96.0;

    double s = dpiScale * g_userScale;
    const double fit = FitScaleLimit(hwnd);
    if (s > fit) s = fit;
    if (s < dpiScale * kMinScale) s = dpiScale * kMinScale;

    Geom g;
    g.dpi = (int)dpi;
    g.s = s;
    const auto box = panelayout::ContentBox();
    g.W = std::max(1, (int)lround((box.right - box.left) * s));
    g.H = std::max(1, (int)lround((box.bottom - box.top) * s));

    const auto& items = panelayout::Items();
    g.mods.reserve(items.size());
    for (size_t i = 0; i < items.size(); ++i) {
        panelayout::Box b;
        if (!panelayout::RectOf(items[i], b)) continue;
        const RECT r = {(int)lround((b.left - box.left) * s), (int)lround((b.top - box.top) * s),
                        (int)lround((b.right - box.left) * s), (int)lround((b.bottom - box.top) * s)};
        ModGeom mg;
        BuildModGeom(mg, items[i].type, items[i].variant, r, (int)i);
        g.mods.push_back(std::move(mg));
    }
    g_geom = std::move(g);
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
                   const std::wstring& sub, HFONT valueFont, const ModGeom& mg) {
    int h = r.bottom - r.top;
    bool big = h >= (int)lround(84 * mg.sy);
    int labelH = (int)lround((big ? 18 : 14) * mg.sy);
    int valueH = (int)lround((big ? 34 : 24) * mg.sy);
    int subH = (int)lround((big ? 18 : 14) * mg.sy); // 始终预留，保证同一行数值对齐
    int top = r.top + (h - (labelH + valueH + subH)) / 2;
    int left = r.left + (int)lround(12 * mg.sx);
    int right = r.right - (int)lround(6 * mg.sx);

    RECT lr = {left, top, right, top + labelH};
    DrawTextLeft(dc, label, lr, mg.fonts->label, theme::TextDim);

    RECT vr = {left, lr.bottom, right, lr.bottom + valueH};
    DrawTextLeft(dc, value, vr, valueFont, theme::Text,
                 DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    if (!sub.empty()) {
        RECT sr = {left, vr.bottom, right, vr.bottom + subH};
        DrawTextLeft(dc, sub, sr, mg.fonts->tiny, theme::TextFaint);
    }
}

void DrawPanelButton(HDC dc, const RECT& r, const wchar_t* text, bool hover, const Fonts& F) {
    FillRectC(dc, r, hover ? theme::Mix(theme::Bg, theme::Primary, 0.85)
                           : theme::Mix(theme::Bg, theme::Primary, 0.45));
    FrameRectC(dc, r, hover ? theme::Text : theme::Border, 1);
    DrawTextC(dc, text, r, F.stat, hover ? theme::Text : theme::TextDim,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

void PaintPanel(HDC dc, const ModGeom& mg, const Fonts& F, uint32_t dayKey) {
    FillRectC(dc, mg.rect, theme::PanelBg);
    FrameRectC(dc, mg.rect, theme::Border, 1);

    Counts c;
    store::GetDay(dayKey, c);

    // ----- 左上角：总计 / 日期 -----
    std::wstring title = dayKey == 0 ? L"总计" : FmtDate(dayKey);
    RECT tr = {mg.date.left + (int)lround(14 * mg.sx), mg.date.top + (int)lround(8 * mg.sy),
               mg.date.right, mg.date.top + (int)lround(50 * mg.sy)};
    DrawTextLeft(dc, title, tr, F.title, HoverAt(mg, kPartDate) ? theme::Hot : theme::Text);

    std::wstring sub;
    if (dayKey == 0) {
        sub = L"共 " + FmtU64((uint64_t)store::DayCount()) + L" 天记录";
    } else {
        int y, m, d;
        SplitDayKey(dayKey, y, m, d);
        sub = FmtWeekdayCn(WeekdayMon(y, m, d));
        sub += L" · 第 " + std::to_wstring(g_page + 1) + L" 页";
    }
    RECT sr = {mg.date.left + (int)lround(14 * mg.sx), mg.date.top + (int)lround(54 * mg.sy),
               mg.date.right - (int)lround(6 * mg.sx), mg.date.bottom - (int)lround(4 * mg.sy)};
    DrawTextLeft(dc, sub, sr, F.label, theme::TextDim);

    // ----- 第一格：键盘 -----
    DrawValueCell(dc, mg.cellA, L"键盘敲击", FmtPlainU64(c.keys) + L" 次", FmtWanCi(c.keys),
                  F.big, mg);
    VLineC(dc, mg.rect.top + (int)lround(10 * mg.sy), mg.rect.bottom - (int)lround(10 * mg.sy),
           mg.cellA.right, theme::Mix(theme::PanelBg, theme::Border, 0.30));

    // ----- 第二格：鼠标移动 -----
    DrawValueCell(dc, mg.cellB, L"鼠标移动", FmtPlainDouble(c.moveM, 2) + L" 米",
                  FmtKmCi(c.moveM), F.big, mg);
    VLineC(dc, mg.rect.top + (int)lround(10 * mg.sy), mg.rect.bottom - (int)lround(10 * mg.sy),
           mg.cellB.right, theme::Mix(theme::PanelBg, theme::Border, 0.30));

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
        DrawValueCell(dc, mg.grid[it.r][it.c], it.label, FmtPlainU64(it.v) + L" 次", FmtWanCi(it.v),
                      F.stat, mg);
    }
    DrawPanelButton(dc, mg.btnSettings, L"设置", HoverAt(mg, kPartSettings), F);
    DrawPanelButton(dc, mg.btnTotal, L"总计", HoverAt(mg, kPartTotal), F);

    // 网格分隔线
    COLORREF div = theme::Mix(theme::PanelBg, theme::Border, 0.30);
    for (int cc = 1; cc < 4; ++cc) {
        int x = mg.cellC.left + cc * ((mg.cellC.right - mg.cellC.left) / 4);
        VLineC(dc, mg.rect.top + (int)lround(18 * mg.sy), mg.rect.bottom - (int)lround(18 * mg.sy),
               x, div);
    }
    HLineC(dc, mg.cellC.left, mg.cellC.right, mg.cellC.top + (mg.cellC.bottom - mg.cellC.top) / 2,
           div);
}

void DrawKeyboard(HDC dc, const ModGeom& mg, const Fonts& F, uint32_t dayKey) {
    Counts c;
    store::GetDay(dayKey, c);
    int maxCount = KeyCountMax(c);
    const auto& keys = kbl::Keys();

    for (size_t i = 0; i < keys.size() && i < mg.keys.size(); ++i) {
        const KeyDef& k = keys[i];
        const RECT& rc = mg.keys[i];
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

        HFONT font = F.key;
        SIZE sz = {};
        HGDIOBJ old = SelectObject(dc, F.key);
        GetTextExtentPoint32W(dc, label, (int)wcslen(label), &sz);
        SelectObject(dc, old);
        if (sz.cx > w - 6) {
            font = F.keySm;
            old = SelectObject(dc, F.keySm);
            GetTextExtentPoint32W(dc, label, (int)wcslen(label), &sz);
            SelectObject(dc, old);
        }
        DrawTextC(dc, label, lr, font, labelColor,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

        // 次数文字的行高门槛按缩放走，否则窗口一小就被判定为“放不下”而整片消失
        if (h >= (int)lround(34 * mg.sy)) {
            RECT cr = {rc.left + 2, rc.bottom - (int)lround(h * 0.38) - 2, rc.right - 2,
                       rc.bottom - 2};
            DrawTextC(dc, std::to_wstring(cnt), cr, F.keyCount, countColor,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }
}

void DrawHeatToggle(HDC dc, const ModGeom& mg, const Fonts& F) {
    // 重置按钮（↻）
    {
        bool rh = HoverAt(mg, kPartKbReset);
        FillRectC(dc, mg.btnKbReset, rh ? theme::Mix(theme::Bg, theme::Primary, 0.85)
                                        : theme::Mix(theme::Bg, theme::Primary, 0.45));
        FrameRectC(dc, mg.btnKbReset, rh ? theme::Text : theme::Border, 1);
        DrawTextC(dc, L"↻", mg.btnKbReset, F.stat, rh ? theme::Text : theme::TextDim,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    bool hover = HoverAt(mg, kPartHeatToggle);
    FillRectC(dc, mg.btnHeat, hover ? theme::Mix(theme::Bg, theme::Primary, 0.85)
                                    : theme::Mix(theme::Bg, theme::Primary, 0.45));
    FrameRectC(dc, mg.btnHeat, hover ? theme::Text : theme::Border, 1);
    const std::wstring label = g_heatMove ? L"光标热力图:移动" : L"光标热力图:点击";
    DrawTextC(dc, label, mg.btnHeat, F.label, hover ? theme::Text : theme::TextDim,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

void PaintHeatPanel(HDC dc, const ModGeom& mg, const Fonts& F, uint32_t dayKey) {
    const auto& items = panelayout::Items();
    const panelayout::Module* m =
        (mg.index >= 0 && mg.index < (int)items.size()) ? &items[mg.index] : nullptr;

    cursorheat::Params cp;
    cp.dayKey = dayKey;
    if (mg.variant == panelayout::kMouseMove) cp.move = true;
    else if (mg.variant == panelayout::kMouseClick) cp.move = false;
    else cp.move = g_heatMove;
    cp.range = g_cfg.cursorRange;
    cp.hardness = g_cfg.cursorHardness;
    cp.mode = g_cfg.cursorColorMode;
    const double zoom = m ? m->zoom : 1.0;
    POINT off = {m ? (LONG)lround(m->offx) : 0, m ? (LONG)lround(m->offy) : 0};
    cursorheat::Paint(dc, mg.heat, cp, zoom, off);
    FrameRectC(dc, mg.rect, theme::Border, 1);

    // 「移动」「点击」变种左上角的透明重置按钮：常态 10%，鼠标靠近渐亮，进 20px 到 80%
    if (mg.variant != panelayout::kMouseSwitch && mg.btnMouseReset.right > mg.btnMouseReset.left) {
        const int w = mg.btnMouseReset.right - mg.btnMouseReset.left;
        const int h = mg.btnMouseReset.bottom - mg.btnMouseReset.top;
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = mem ? CreateCompatibleBitmap(dc, w, h) : nullptr;
        if (mem && bmp) {
            HGDIOBJ old = SelectObject(mem, bmp);
            const RECT br = {0, 0, w, h};
            FillRectC(mem, br, theme::Mix(theme::Bg, theme::Primary, 0.85));
            FrameRectC(mem, br, theme::Text, 1);
            DrawTextC(mem, L"↻", br, F.stat, theme::Text,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            BLENDFUNCTION bf = {AC_SRC_OVER, 0, ResetButtonAlpha(mg), 0};
            AlphaBlend(dc, mg.btnMouseReset.left, mg.btnMouseReset.top, w, h, mem, 0, 0, w, h, bf);
            SelectObject(mem, old);
            DeleteObject(bmp);
        }
        if (mem) DeleteDC(mem);
    }
}

// 键盘渲染缓存：只有按键计数或样式变化时才重画，其余帧直接贴图
struct KbCache {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    int w = 0, h = 0;
    uint64_t key = 0;
};
KbCache g_kbCache;

uint64_t KeyboardFingerprint(uint32_t dayKey) {
    Counts c;
    store::GetDay(dayKey, c);
    const uint64_t kMix = 1099511628211ull;
    uint64_t h = 1469598103934665603ull;
    h = (h ^ c.keys) * kMix;
    for (int i = 0; i < KEY_SLOTS; ++i) h = (h ^ c.kc[i]) * kMix;
    // 主题颜色/渐变也进指纹，换配色后缓存自动失效
    const COLORREF th[] = {theme::Bg, theme::PanelBg, theme::Text, theme::Hot, theme::Border,
                           theme::KeyBorder, theme::HeatAt(0.0), theme::HeatAt(0.25),
                           theme::HeatAt(0.5), theme::HeatAt(0.75), theme::HeatAt(1.0)};
    for (COLORREF x : th) h = (h ^ (uint64_t)x) * kMix;
    return h ^ ((uint64_t)dayKey << 32);
}

void PaintKeyboardCached(HDC dc, const ModGeom& mg, const Fonts& F, uint32_t dayKey) {
    const int w = mg.rect.right - mg.rect.left, h = mg.rect.bottom - mg.rect.top;
    if (w <= 0 || h <= 0) {
        DrawKeyboard(dc, mg, F, dayKey);
        return;
    }
    const uint64_t key = KeyboardFingerprint(dayKey) ^ ((uint64_t)w << 40) ^
                         ((uint64_t)h << 20) ^ (uint64_t)mg.keys.size() ^
                         ((uint64_t)lround(mg.sx * 1000.0) << 52);
    if (!g_kbCache.dc || g_kbCache.w != w || g_kbCache.h != h || g_kbCache.key != key) {
        if (g_kbCache.dc) DeleteDC(g_kbCache.dc);
        if (g_kbCache.bmp) DeleteObject(g_kbCache.bmp);
        g_kbCache = KbCache{};
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = mem ? CreateCompatibleBitmap(dc, w, h) : nullptr;
        if (!mem || !bmp) {
            if (mem) DeleteDC(mem);
            if (bmp) DeleteObject(bmp);
            DrawKeyboard(dc, mg, F, dayKey);
            return;
        }
        SelectObject(mem, bmp);
        FillRectC(mem, {0, 0, w, h}, theme::Bg);   // 未初始化的位图是黑的，先铺窗口底色
        ModGeom lm = mg;   // 平移到 (0,0) 再画（viewport 对部分 GDI 绘制不可靠）
        const int dx = -mg.rect.left, dy = -mg.rect.top;
        lm.rect.left += dx; lm.rect.right += dx; lm.rect.top += dy; lm.rect.bottom += dy;
        for (RECT& r : lm.keys) {
            r.left += dx; r.right += dx; r.top += dy; r.bottom += dy;
        }
        DrawKeyboard(mem, lm, F, dayKey);
        g_kbCache.dc = mem;
        g_kbCache.bmp = bmp;
        g_kbCache.w = w;
        g_kbCache.h = h;
        g_kbCache.key = key;
    }
    BitBlt(dc, mg.rect.left, mg.rect.top, w, h, g_kbCache.dc, 0, 0, SRCCOPY);
}

void PaintAll(HDC dc) {
    FillRectC(dc, {0, 0, g_geom.W, g_geom.H}, theme::Bg);
    for (const ModGeom& mg : g_geom.mods) {
        if (!mg.fonts) continue;
        const Fonts& F = *mg.fonts;
        if (mg.type == panelayout::kData) {
            PaintPanel(dc, mg, F, g_viewDay);
        } else if (mg.type == panelayout::kKeyboard) {
            PaintKeyboardCached(dc, mg, F, g_viewDay);
            if (mg.variant == panelayout::kKbWithToggle) DrawHeatToggle(dc, mg, F);
        } else {
            PaintHeatPanel(dc, mg, F, g_viewDay);
        }
    }
}

// 当前视图的数据指纹：定时器发现变了才重绘，避免空转
uint64_t StatsFingerprint() {
    const uint64_t kMix = 1099511628211ull;
    uint64_t h = 1469598103934665603ull;
    AtomicCounts* a = nullptr;
    if (g_viewDay == 0) a = &store::LiveTotal();
    else if (g_viewDay == store::TodayKey()) a = &store::LiveToday();
    if (a) {
        const uint64_t v[] = {a->keys.load(std::memory_order_relaxed),
                              a->lb.load(std::memory_order_relaxed),
                              a->rb.load(std::memory_order_relaxed),
                              a->mb.load(std::memory_order_relaxed),
                              a->back.load(std::memory_order_relaxed),
                              a->forward.load(std::memory_order_relaxed),
                              a->wUp.load(std::memory_order_relaxed),
                              a->wDn.load(std::memory_order_relaxed)};
        for (uint64_t x : v) h = (h ^ x) * kMix;
        const double m = a->moveM.load(std::memory_order_relaxed);
        uint64_t mb = 0;
        std::memcpy(&mb, &m, sizeof(mb));
        h = (h ^ mb) * kMix;
        for (int i = 0; i < KEY_SLOTS; ++i)
            h = (h ^ a->kc[i].load(std::memory_order_relaxed)) * kMix;
    }
    h = (h ^ cursorstore::DataStamp()) * kMix;
    return h;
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

Hit HitTest(POINT pt) {
    for (const ModGeom& mg : g_geom.mods) {
        if (mg.type == panelayout::kData) {
            if (PtInRect(&mg.btnSettings, pt)) return {mg.index, kPartSettings};
            if (PtInRect(&mg.btnTotal, pt)) return {mg.index, kPartTotal};
            if (PtInRect(&mg.date, pt)) return {mg.index, kPartDate};
        } else if (mg.type == panelayout::kKeyboard) {
            if (mg.variant == panelayout::kKbWithToggle) {
                if (PtInRect(&mg.btnHeat, pt)) return {mg.index, kPartHeatToggle};
                if (PtInRect(&mg.btnKbReset, pt)) return {mg.index, kPartKbReset};
            }
        } else {
            if (mg.variant != panelayout::kMouseSwitch && PtInRect(&mg.btnMouseReset, pt))
                return {mg.index, kPartMouseReset};
            if (PtInRect(&mg.heat, pt)) return {mg.index, kPartHeat};
        }
    }
    return {};
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            ApplyDarkFrame(hwnd);
            ComputeGeom(hwnd);
            ApplyWindowSize(hwnd);
            SetTimer(hwnd, 1, 16, nullptr);   // 界面刷新定时器（约 60fps）
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            const double frameStart = QpcMs();
            const uint64_t fpAtStart = StatsFingerprint();
            BackBuffer bb;
            if (bb.Begin(hwnd)) {
                PaintAll(bb.dc);
                BitBlt(dc, 0, 0, bb.w, bb.h, bb.dc, 0, 0, SRCCOPY);
                bb.End();
            }
            EndPaint(hwnd, &ps);
            g_lastPaintStart = frameStart;
            g_drawnFp = fpAtStart;
            // 数据还在变就按 60fps 接着画，剩下的时间用一次性定时器补上
            if (StatsFingerprint() != fpAtStart) {
                const double nextAt = frameStart + 1000.0 / 60.0;
                const double nowMs = QpcMs();
                if (nowMs >= nextAt)
                    InvalidateRect(hwnd, nullptr, FALSE);
                else
                    SetTimer(hwnd, 4, (UINT)std::max(1.0, nextAt - nowMs), nullptr);
            }
            return 0;
        }
        case WM_TIMER:
            if (wParam == 1) {
                // 界面刷新：最小化时暂停；后台兜底检查数据是否有变化
                if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return 0;
                input::DrainCursorPoints();   // 光标点按帧落进热力图数据，不再等 1 秒一次
                if (StatsFingerprint() != g_drawnFp) InvalidateRect(hwnd, nullptr, FALSE);
            } else if (wParam == 3) {
                TickHold();
            } else if (wParam == 4) {
                // 帧节奏补点：绘制完剩下的时间到下一帧再画
                KillTimer(hwnd, 4);
                if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) InvalidateRect(hwnd, nullptr, FALSE);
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
            for (const ModGeom& mg : g_geom.mods) {
                if (mg.type == panelayout::kMouse && PtInRect(&mg.heat, sp)) {
                    if (mg.index >= 0 && mg.index < (int)panelayout::Items().size()) {
                        auto& m = panelayout::Items()[mg.index];
                        const double f = (GET_WHEEL_DELTA_WPARAM(wParam) > 0) ? 1.15 : 1.0 / 1.15;
                        m.zoom = std::clamp(m.zoom * f, 0.25, 8.0);
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                }
            }
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            StepPages(delta > 0 ? -1 : 1);
            return 0;
        }
        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            g_mouseClient = pt;
            {
                TRACKMOUSEEVENT tme = {sizeof(tme)};
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
            }
            {
                const bool nearReset = MouseNearReset(pt);
                if (nearReset || g_nearReset) {
                    g_nearReset = nearReset;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            if (g_dragMod >= 0) {
                if (g_dragMod < (int)panelayout::Items().size()) {
                    auto& m = panelayout::Items()[g_dragMod];
                    m.offx = g_dragOffX0 + (pt.x - g_heatDragStart.x);
                    m.offy = g_dragOffY0 + (pt.y - g_heatDragStart.y);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            Hit hit = HitTest(pt);
            if (hit.mod != g_hoverMod || hit.part != g_hoverPart) {
                g_hoverMod = hit.mod;
                g_hoverPart = hit.part;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, (hit.mod >= 0) ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_MOUSELEAVE: {
            g_mouseClient = {-100000, -100000};
            if (g_nearReset) {
                g_nearReset = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            Hit hit = HitTest(pt);
            if (hit.part == kPartHeat && hit.mod >= 0 &&
                hit.mod < (int)panelayout::Items().size()) {
                g_dragMod = hit.mod;
                g_heatDragStart = pt;
                g_dragOffX0 = panelayout::Items()[hit.mod].offx;
                g_dragOffY0 = panelayout::Items()[hit.mod].offy;
                SetCapture(hwnd);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (g_dragMod >= 0) {
                g_dragMod = -1;
                ReleaseCapture();
                return 0;
            }
            Hit hit = HitTest(pt);
            switch (hit.part) {
                case kPartSettings: app::OpenSettings(); return 0;
                case kPartTotal:
                    StepPages(-g_page);
                    return 0;
                case kPartDate:
                    calendar::Open(hwnd, g_viewDay == 0 ? store::TodayKey() : g_viewDay);
                    return 0;
                case kPartHeatToggle:
                    g_heatMove = !g_heatMove;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                case kPartKbReset:
                    for (auto& m : panelayout::Items()) {
                        if (m.type == panelayout::kMouse && m.variant == panelayout::kMouseSwitch) {
                            m.zoom = 1.0;
                            m.offx = m.offy = 0.0;
                        }
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                case kPartMouseReset:
                    if (hit.mod >= 0 && hit.mod < (int)panelayout::Items().size()) {
                        auto& m = panelayout::Items()[hit.mod];
                        m.zoom = 1.0;
                        m.offx = m.offy = 0.0;
                    }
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
            for (auto& e : g_fontCache) DestroyFonts(e.fonts);
            g_fontCache.clear();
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
    g_hoverMod = -1;
    g_hoverPart = kPartNone;
    g_dragMod = -1;
    ComputeGeom(g_hwnd);
    ApplyWindowSize(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void SetUserScale(double s) {
    g_userScale = std::clamp(s, kMinScale, kMaxScale);
    g_cfg.winScale = (int)lround(g_userScale * 100.0);
    if (!g_hwnd) return;
    ComputeGeom(g_hwnd);
    ApplyWindowSize(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

double UserScale() { return g_userScale; }

void OnDayRollover() {
    g_page = 0;
    UpdateViewDay();
    Repaint();
}

// 供布局管理器画元素预览（真实数据）
void PaintModulePreview(HDC dc, int type, int variant, const RECT& rect, uint32_t dayKey) {
    FillRectC(dc, rect, theme::Bg);   // 预览底图：跟主窗口底色一致，否则键盘区是黑的
    ModGeom mg;
    BuildModGeom(mg, type, variant, rect, -1);
    if (!mg.fonts) return;
    const Fonts& F = *mg.fonts;
    if (type == panelayout::kData) {
        PaintPanel(dc, mg, F, dayKey);
    } else if (type == panelayout::kKeyboard) {
        DrawKeyboard(dc, mg, F, dayKey);
        if (variant == panelayout::kKbWithToggle) DrawHeatToggle(dc, mg, F);
    } else {
        PaintHeatPanel(dc, mg, F, dayKey);
    }
}

uint32_t CurrentDayKey() { return g_viewDay; }
int CurrentPage() { return g_page; }
HWND Window() { return g_hwnd; }

// 顶部详细信息面板的屏幕矩形（日历用它来对齐左上角）
RECT PanelScreenRect() {
    RECT r = {0, 0, 0, 0};
    if (!g_hwnd) return r;
    for (const ModGeom& mg : g_geom.mods) {
        if (mg.type != panelayout::kData) continue;
        POINT tl = {mg.rect.left, mg.rect.top};
        POINT br = {mg.rect.right, mg.rect.bottom};
        ClientToScreen(g_hwnd, &tl);
        ClientToScreen(g_hwnd, &br);
        r.left = tl.x;
        r.top = tl.y;
        r.right = br.x;
        r.bottom = br.y;
        break;
    }
    return r;
}

RECT DateButtonScreenRect() {
    RECT r = {0, 0, 0, 0};
    if (!g_hwnd) return r;
    for (const ModGeom& mg : g_geom.mods) {
        if (mg.type != panelayout::kData) continue;
        POINT tl = {mg.date.left, mg.date.bottom};
        ClientToScreen(g_hwnd, &tl);
        r.left = tl.x;
        r.top = tl.y;
        r.right = tl.x + 1;
        r.bottom = tl.y + 1;
        break;
    }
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
        for (auto& m : panelayout::Items()) {
            if (m.type == panelayout::kMouse) {
                m.zoom = 1.0;
                m.offx = m.offy = 0.0;
            }
        }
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
