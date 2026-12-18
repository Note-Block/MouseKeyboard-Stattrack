#include "ui/calendar.h"

#include "app/app.h"
#include "core/config.h"
#include "store/store.h"
#include "ui/theme.h"
#include "ui/appicon.h"
#include "ui/ui.h"
#include "core/util.h"

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

constexpr DWORD kWinStyle = WS_POPUP | WS_THICKFRAME;   // 带边框才有系统阴影

namespace calendar {
namespace {

enum class View { Day, Month, Year }; // 日历 / 月历 / 年历

struct CalCell {
    RECT         rc = {};
    int          index = -1;
    bool         inRange = false;
    bool         isToday = false;
    bool         isPreview = false;
    uint32_t     dayKey = 0;           // 该格对应的日期（日视图连续日历用）
    bool         isOther = false;      // 相邻月份补位的日期
    uint32_t     otherKey = 0;         // 补位格的日期
    bool         hasData = false;
    bool         leftAlign = false;
    double       heat = 0.0;
    uint64_t     keys = 0;
    uint64_t     clicks = 0;
    double       moveM = 0.0;
    std::wstring big;
    std::wstring line1;
    std::wstring line2;
};

HWND  g_hwnd = nullptr;
HWND  g_owner = nullptr;
Fonts g_fonts;
int   g_dpi = 96;
double g_s = 1.0;
View  g_view = View::Day;
int   g_year = 2025;
int   g_month = 1;
int   g_yearTop = 2020;
int   g_W = 0, g_H = 0;

RECT g_prev = {}, g_next = {}, g_titleSm = {}, g_titleBig = {},
     g_totalBtn = {};
std::vector<CalCell> g_cells;
RECT g_weekRow[7] = {};
RECT g_stepUp = {}, g_stepDown = {};   // 上下步进按钮
RECT g_returnBtn = {};                 // 回到当前查看的页

// 动画：Slide = 时间上下翻；ScaleFade = 层级切换（缩放 + 淡入淡出）
enum class AnimKind { None, Slide, ScaleFade };
struct Anim {
    AnimKind  kind = AnimKind::None;
    HBITMAP   prev = nullptr;
    int       w = 0, h = 0;
    int       dir = 1;      // Slide: +1 新内容自下而上进入 / -1 自上而下
                            // ScaleFade: +1 缩小（往外看）/ -1 放大（往里进）
    ULONGLONG start = 0;
    static constexpr int kDuration = 200;   // 毫秒
};
Anim g_anim;
void FreeAnim();       // 前置声明（CloseInternal 先用到）
bool ClampView();
bool g_neighborPaint = false;   // 正在画相邻页时不要夹紧
void ResetScroll();
void StartDrop(bool closing);
bool g_shown = false;

// 打开/关闭：下拉动画
struct DropAnim {
    bool      active = false;
    bool      closing = false;
    ULONGLONG start = 0;
    int x = 0, y = 0, w = 0, h = 0;
};
DropAnim g_drop;
constexpr int kDropMs = 200;

// 滚轮平滑滚动
double g_scroll = 0.0;        // 当前偏移（像素，向下为正）
double g_scrollTarget = 0.0;
bool   g_dimPath = false;     // 画邻页时压暗
int    g_hoverCell = -1;      // 悬停的格子索引
int    g_hoverBtn = 0;        // 悬停的按钮：1 ▲ 2 ▼ 3 总计 4 年历上翻 5 年历下翻
int    g_dashPhase = 0;       // 今天点线的相位（缓慢移动）
uint32_t g_dayBase = 0;       // 日视图：6 行对齐网格的第一天（连续日历的锚点）
constexpr int kDayRows = 12;  // 日视图渲染 12 行：上 3 + 可见 6 + 下 3（滚动缓冲）
constexpr int kDayPadRows = 3;

constexpr int YEARLIST_ROWS = 8;
constexpr int MIN_YEAR = 1990;

// 边界：最早数据前 1 个周期 ~ 今天后 1 个周期
int CurrentYear();   // 前置声明
bool DayCanShift(int dir);   // 前置声明

int FirstDataYear() {
    int y = 0, m = 0, d = 0;
    SplitDayKey(store::FirstDayKey(), y, m, d);
    return y;
}

int MonthIdxOf(uint32_t key) {
    int y = 0, m = 0, d = 0;
    SplitDayKey(key, y, m, d);
    return y * 12 + (m - 1);
}

int MonthIdxLow()  { return MonthIdxOf(store::FirstDayKey()) - 1; }   // 最早月前一个月
int MonthIdxHigh() { return MonthIdxOf(store::TodayKey()) + 1; }      // 本月后一个月
// 允许访问的年份 = 包含“允许访问月份”的那些年
int AllowedYearLow()  { return MonthIdxLow() / 12; }
int AllowedYearHigh() { return MonthIdxHigh() / 12; }

// 有数据的年份范围
int DataYearLow()  { return FirstDataYear(); }
int DataYearHigh() { return CurrentYear(); }

// 年历页顶年份：可视 8 行里必须至少有一个“有数据的年”
int YearTopLow()  { return std::max(MIN_YEAR + YEARLIST_ROWS - 1, DataYearLow()); }
int YearTopHigh() { return std::max(YearTopLow(), DataYearHigh() + YEARLIST_ROWS - 1); }

int CurrentYear() {
    int y, m, d;
    SplitDayKey(store::TodayKey(), y, m, d);
    return y;
}

// ---------------- 内容 ----------------
std::wstring CellLine1(uint64_t keys) { return L"键盘:" + FmtPlainU64(keys); }

std::wstring CellLine2(double meters, uint64_t clicks) {
    return L"鼠标:" + FmtPlainU64((uint64_t)llround(meters)) + L"M," + FmtPlainU64(clicks);
}

// 热力公式：键盘 60% + 鼠标按键 10% + 移动距离 30%（单位：米）
double HeatScore(uint64_t keys, uint64_t clicks, double moveM) {
    return (double)keys * 0.6 + (double)clicks * 0.1 + moveM * 0.3;
}

// 全局范围：日 → 所有日；月 → 所有月；年 → 所有年（不局限当前页）
struct HeatRange {
    double lo = 0.0, hi = 0.0;
    bool empty = true;
    double Map(double v) const {
        if (empty) return 1.0;                 // 没有历史数据：当作最热
        if (hi - lo < 1e-9) return 1.0;        // 全部相同：当作最热
        return std::clamp((v - lo) / (hi - lo), 0.0, 1.0);
    }
};

HeatRange ComputeRange() {
    HeatRange r;
    const auto& days = store::Days();
    if (g_view == View::Day || days.empty()) {
        for (const auto& kv : days) {
            double sc = HeatScore(kv.second.keys, kv.second.clicks, kv.second.moveM);
            if (r.empty) { r.lo = r.hi = sc; r.empty = false; }
            else { r.lo = std::min(r.lo, sc); r.hi = std::max(r.hi, sc); }
        }
        return r;
    }
    // 月/年：先把所有日按周期聚合
    std::map<uint32_t, std::pair<uint64_t, std::pair<uint64_t, double>>> agg;  // key → keys,(clicks,move)
    for (const auto& kv : days) {
        int y = 0, m = 0, d = 0;
        SplitDayKey(kv.first, y, m, d);
        uint32_t k = (g_view == View::Month) ? MonthOfYearKey(kv.first) : (uint32_t)y;
        auto& a = agg[k];
        a.first += kv.second.keys;
        a.second.first += kv.second.clicks;
        a.second.second += kv.second.moveM;
    }
    for (const auto& kv : agg) {
        double sc = HeatScore(kv.second.first, kv.second.second.first, kv.second.second.second);
        if (r.empty) { r.lo = r.hi = sc; r.empty = false; }
        else { r.lo = std::min(r.lo, sc); r.hi = std::max(r.hi, sc); }
    }
    return r;
}

void FillHeat(std::vector<CalCell>& cells) {
    HeatRange range = ComputeRange();
    for (auto& c : cells) {
        if (!c.inRange) {
            c.heat = 0;
            c.hasData = false;
            c.line1.clear();
            c.line2.clear();
            continue;
        }
        c.hasData = (c.keys + c.clicks) > 0 || c.moveM > 0;
        if (!c.hasData) {
            c.heat = 0;
            c.line1.clear();
            c.line2.clear();
            continue;
        }
        c.heat = range.Map(HeatScore(c.keys, c.clicks, c.moveM));
    }
}

int Pad() { return (int)lround(18 * g_s); }
int HeaderH() { return (int)lround(90 * g_s); }
int WeekH() { return (int)lround(24 * g_s); }

void ComputeSize() {
    int w = (int)lround(760 * g_s);
    int h = (int)lround(780 * g_s);
    // 保证放进当前显示器工作区
    POINT pt = {0, 0};
    if (g_owner) {
        RECT orc;
        GetWindowRect(g_owner, &orc);
        pt.x = orc.left;
        pt.y = orc.top;
    }
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    int workW = mi.rcWork.right - mi.rcWork.left;
    int workH = mi.rcWork.bottom - mi.rcWork.top;
    g_W = std::min(w, (int)(workW * 0.92));
    g_H = std::min(h, (int)(workH * 0.92));
}

// 三种视图共用同一窗口尺寸，只是格子排布不同
void ComputeLayout() {
    int pad = Pad();

    g_prev = {pad, pad + (int)lround(24 * g_s), pad + (int)lround(40 * g_s),
              pad + (int)lround(64 * g_s)};
    g_next = {g_W - pad - (int)lround(40 * g_s), pad + (int)lround(24 * g_s), g_W - pad,
              pad + (int)lround(64 * g_s)};
    // 工具栏：▲ ▼ 与 总计 同一高度、同一水平线
    {
        const int tbH = (int)lround(28 * g_s);
        const int tbY = g_prev.top + ((g_prev.bottom - g_prev.top) - tbH) / 2;
        const int zw = tbH;
        const int totalW = (int)lround(76 * g_s);
        const int gapb = (int)lround(8 * g_s);
        int right = g_W - pad;
        g_totalBtn = {right - totalW, tbY, right, tbY + tbH};
        int x = g_totalBtn.left - gapb - zw;
        g_stepDown = {x, tbY, x + zw, tbY + tbH};
        x -= gapb + zw;
        g_stepUp = {x, tbY, x + zw, tbY + tbH};
        x -= gapb + zw;
        g_returnBtn = {x, tbY, x + zw, tbY + tbH};
    }
    g_titleSm = {pad + (int)lround(52 * g_s), pad + (int)lround(8 * g_s),
                 pad + (int)lround(420 * g_s), pad + (int)lround(34 * g_s)};
    g_titleBig = {pad + (int)lround(52 * g_s), pad + (int)lround(32 * g_s),
                  pad + (int)lround(420 * g_s), pad + (int)lround(76 * g_s)};

    int cx0 = pad, cy0 = pad + HeaderH();
    int cw = g_W - 2 * pad;
    int ch = g_H - cy0 - pad;

    g_cells.clear();
    if (g_view == View::Day) {
        int weekH = WeekH();
        for (int i = 0; i < 7; ++i) {
            int cw7 = cw / 7;
            int x = cx0 + i * cw7;
            g_weekRow[i] = {x, cy0, x + cw7, cy0 + weekH};
        }
        int top = cy0 + weekH;
        int availH = g_H - top - pad;
        int gap = (int)lround(6 * g_s);
        int side = std::min((cw - 6 * gap) / 7, (availH - 5 * gap) / 6);
        side = std::max(side, (int)lround(40 * g_s));
        int gridW = 7 * side + 6 * gap;
        int gridH = 6 * side + 5 * gap;
        int x0 = cx0 + (cw - gridW) / 2;
        int y0 = top + (availH - gridH) / 2;
        int stride = side + gap;
        for (int r = 0; r < kDayRows; ++r) {
            for (int c = 0; c < 7; ++c) {
                CalCell cell;
                int x = x0 + c * stride;
                int y = y0 + (r - kDayPadRows) * stride;
                cell.rc = {x, y, x + side, y + side};
                g_cells.push_back(cell);
            }
        }
    } else if (g_view == View::Month) {
        int gap = (int)lround(10 * g_s);
        int side = std::min((cw - 3 * gap) / 4, (ch - 2 * gap) / 3);
        side = std::max(side, (int)lround(70 * g_s));
        int gridW = 4 * side + 3 * gap;
        int gridH = 3 * side + 2 * gap;
        int x0 = cx0 + (cw - gridW) / 2;
        int y0 = cy0 + (ch - gridH) / 2;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 4; ++c) {
                CalCell cell;
                int x = x0 + c * (side + gap);
                int y = y0 + r * (side + gap);
                cell.rc = {x, y, x + side, y + side};
                g_cells.push_back(cell);
            }
        }
    } else {
        // 年历：整块 body 均分 8 行（翻页交给顶栏 ▲▼）
        int gapY = (int)lround(4 * g_s);
        int rowH = (ch - (YEARLIST_ROWS - 1) * gapY) / YEARLIST_ROWS;
        rowH = std::max(rowH, (int)lround(30 * g_s));
        for (int r = 0; r < YEARLIST_ROWS; ++r) {
            CalCell cell;
            int y = cy0 + r * (rowH + gapY);
            cell.rc = {cx0, y, cx0 + cw, y + rowH};
            g_cells.push_back(cell);
        }
    }
}

void ResetDayBase() {
    uint32_t first = MakeDayKey(g_year, g_month, 1);
    int firstDow = WeekdayMon(g_year, g_month, 1);
    g_dayBase = DayKeyAddDays(first, -firstDow);
}

// 根据锚点同步表头显示的月份（取可见区域中间那天）
void SyncDayHeader() {
    uint32_t center = DayKeyAddDays(g_dayBase, 17);
    int y = 0, m = 0, d = 0;
    SplitDayKey(center, y, m, d);
    g_year = y;
    g_month = m;
}

void BuildDayCells() {
    uint32_t today = store::TodayKey();
    uint32_t preview = ui::CurrentDayKey();
    for (int i = 0; i < (int)g_cells.size(); ++i) {
        CalCell& c = g_cells[i];
        uint32_t key = DayKeyAddDays(g_dayBase, i - kDayPadRows * 7);
        c.dayKey = key;
        int ky = 0, km = 0, kd = 0;
        SplitDayKey(key, ky, km, kd);
        c.index = kd;
        c.inRange = true;
        c.isOther = (ky != g_year || km != g_month);   // 非当前月 → 变暗
        c.otherKey = key;
        DaySummary st = store::Summary(key);
        c.keys = st.keys;
        c.clicks = st.clicks;
        c.moveM = st.moveM;
        c.isToday = (key == today);
        c.isPreview = (preview != 0 && key == preview);
        c.big = std::to_wstring(kd);
        bool future = DayKeyDiff(key, today) > 0;
        c.line1 = future ? std::wstring() : CellLine1(st.keys);
        c.line2 = future ? std::wstring() : CellLine2(st.moveM, st.clicks);
    }
    FillHeat(g_cells);
}

void BuildMonthCells() {
    uint32_t today = store::TodayKey();
    uint32_t preview = ui::CurrentDayKey();
    int ty, tm, td;
    SplitDayKey(today, ty, tm, td);
    int pvY = 0, pvM = 0;
    if (preview != 0) {
        int pd = 0;
        SplitDayKey(preview, pvY, pvM, pd);
    }
    (void)td;

    for (int i = 0; i < (int)g_cells.size(); ++i) {
        CalCell& c = g_cells[i];
        int mon = i + 1;
        c.index = mon;
        c.inRange = true;
        uint32_t a = MakeDayKey(g_year, mon, 1);
        uint32_t b = MakeDayKey(g_year, mon, DaysInMonth(g_year, mon));
        DaySummary s = store::SummaryRange(a, b);
        c.keys = s.keys;
        c.clicks = s.clicks;
        c.moveM = s.moveM;
        c.isToday = (g_year == ty && mon == tm);
        c.isPreview = (preview != 0 && g_year == pvY && mon == pvM);
        wchar_t buf[16];
        swprintf_s(buf, L"%d月", mon);
        c.big = buf;
        c.line1 = CellLine1(c.keys);
        c.line2 = CellLine2(c.moveM, c.clicks);
    }
    FillHeat(g_cells);
}

void BuildYearCells() {
    uint32_t today = store::TodayKey();
    uint32_t preview = ui::CurrentDayKey();
    int ty, tm, td;
    SplitDayKey(today, ty, tm, td);
    int pvY = 0;
    if (preview != 0) {
        int pm = 0, pd = 0;
        SplitDayKey(preview, pvY, pm, pd);
    }
    (void)tm; (void)td;

    for (int i = 0; i < (int)g_cells.size(); ++i) {
        CalCell& c = g_cells[i];
        // 列表自上而下由旧到新（上小下大）
        int year = g_yearTop - (YEARLIST_ROWS - 1 - i);
        (void)0;
        c.index = year;
        c.inRange = year >= MIN_YEAR;
        c.leftAlign = true;
        DaySummary s = store::SummaryRange(MakeDayKey(year, 1, 1), MakeDayKey(year, 12, 31));
        c.keys = s.keys;
        c.clicks = s.clicks;
        c.moveM = s.moveM;
        c.isToday = (year == ty);
        c.isPreview = (preview != 0 && year == pvY);
        c.big = std::to_wstring(year);
        c.line1 = CellLine1(c.keys);
        c.line2 = CellLine2(c.moveM, c.clicks);
    }
    FillHeat(g_cells);
}

void BuildContent() {
    if (!g_neighborPaint) ClampView();   // 任何越界状态立刻夹回边界（邻页绘制除外）
    ComputeLayout();
    switch (g_view) {
        case View::Day: BuildDayCells(); break;
        case View::Month: BuildMonthCells(); break;
        case View::Year: BuildYearCells(); break;
    }
}

void PositionWindow() {
    // 左上角对齐顶部详细信息面板（这样会盖住“总计/日期”触发按钮，不会被重复点击）
    RECT d = ui::PanelScreenRect();
    int x = d.right > d.left ? d.left : 0;
    int y = d.bottom > d.top ? d.top : 0;

    HMONITOR mon = MonitorFromPoint({x, y}, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    RECT work = mi.rcWork;
    const SIZE outer = OuterSizeForClient(g_W, g_H, kWinStyle, g_dpi);
    if (x + outer.cx > work.right - 8) x = work.right - outer.cx - 8;
    if (x < work.left + 8) x = work.left + 8;
    if (y + outer.cy > work.bottom - 8) y = work.bottom - outer.cy - 8;
    if (y < work.top + 8) y = work.top + 8;
    SetWindowPos(g_hwnd, HWND_TOP, x, y, outer.cx, outer.cy, SWP_NOACTIVATE);
}

// ---------------- 绘制 ----------------
void DrawArrow(HDC dc, const RECT& rc, bool left, COLORREF color) {
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int d = (int)lround(6 * g_s);
    int w = std::max(1, (int)lround(2 * g_s));
    HPEN pen = CreatePen(PS_SOLID, w, color);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    if (left) {
        MoveToEx(dc, cx + d, cy - d, nullptr);
        LineTo(dc, cx - d, cy);
        LineTo(dc, cx + d, cy + d);
    } else {
        MoveToEx(dc, cx - d, cy - d, nullptr);
        LineTo(dc, cx + d, cy);
        LineTo(dc, cx - d, cy + d);
    }
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

// 四角框（表示当前预览的日期）
int BodyTopY() { return Pad() + HeaderH(); }

// 可滚动的格子区域（日视图在星期行下方，月/年视图从 body 顶部开始）
RECT CellsArea() {
    int top = BodyTopY();
    if (g_view == View::Day) top += WeekH();
    return RECT{Pad(), top, g_W - Pad(), g_H - Pad()};
}

int PageHeight() {
    RECT a = CellsArea();
    return std::max(1, (int)(a.bottom - a.top));
}

// 一页内容的实际高度（含页间距），滚动时用这个值让上下页无缝拼接
// 滚动时真正可见的槽位：只包含当前页内容（+页间距），避免邻页从边缘漏出
RECT ScrollSlot() {
    RECT a = CellsArea();
    if (g_cells.empty()) return a;
    int top = (int)g_cells.front().rc.top;
    int bottom = (int)g_cells.back().rc.bottom;
    if (g_view == View::Day && g_cells.size() >= (size_t)(kDayRows * 7)) {
        top = (int)g_cells[kDayPadRows * 7].rc.top;
        bottom = (int)g_cells[kDayRows * 7 - 1].rc.bottom;
    }
    RECT r = {a.left, top, a.right, bottom + (int)lround(4 * g_s)};
    RECT out{};
    IntersectRect(&out, &r, &a);
    return out;
}

int RowStride() {
    if (g_cells.size() < 8) return 1;
    return std::max(1, (int)(g_cells[7].rc.top - g_cells[0].rc.top));
}

int PageSpan() {
    if (g_cells.empty()) return PageHeight();
    int top = (int)g_cells.front().rc.top;
    int bottom = (int)g_cells.back().rc.bottom;
    for (const auto& c : g_cells) bottom = std::max(bottom, (int)c.rc.bottom);
    int gap = g_view == View::Day     ? (int)lround(6 * g_s)
              : g_view == View::Month ? (int)lround(10 * g_s)
                                      : (int)lround(4 * g_s);
    return std::max(1, bottom - top + gap);
}

// 无数据：45° 斜格栅填充
void DrawHatch(HDC dc, const RECT& rc, COLORREF c) {
    int save = SaveDC(dc);
    IntersectClipRect(dc, rc.left, rc.top, rc.right, rc.bottom);
    int step = std::max(4, (int)lround(9 * g_s));
    int h = rc.bottom - rc.top;
    HPEN pen = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ old = SelectObject(dc, pen);
    for (int x = rc.left - h; x < rc.right; x += step) {
        MoveToEx(dc, x, rc.bottom, nullptr);
        LineTo(dc, x + h, rc.top);
    }
    SelectObject(dc, old);
    DeleteObject(pen);
    RestoreDC(dc, save);
}

// 邻页压暗
COLORREF DimC(COLORREF c) { return g_dimPath ? theme::Mix(c, RGB(0, 0, 0), 0.5) : c; }

// 今天：向外描边的点线（缓慢移动）
void DrawDottedRect(HDC dc, const RECT& r, COLORREF c, int phase) {
    const int dash = std::max(2, (int)lround(4 * g_s));
    const int gap = std::max(2, (int)lround(4 * g_s));
    const int th = std::max(3, (int)lround(3 * g_s));
    int period = dash + gap;
    int ph = phase % period;
    auto hline = [&](int x1, int x2, int y) {
        for (int x = x1 - ph; x < x2; x += period) {
            int a = std::max(x1, x), b = std::min(x2, x + dash);
            if (b > a) FillRectC(dc, {a, y, b, y + th}, c);
        }
    };
    auto vline = [&](int y1, int y2, int x) {
        for (int y = y1 - ph; y < y2; y += period) {
            int a = std::max(y1, y), b = std::min(y2, y + dash);
            if (b > a) FillRectC(dc, {x, a, x + th, b}, c);
        }
    };
    hline(r.left, r.right, r.top);
    hline(r.left, r.right, r.bottom - th);
    vline(r.top, r.bottom, r.left);
    vline(r.top, r.bottom, r.right - th);
}

void DrawCorners(HDC dc, const RECT& r, COLORREF c) {
    int cellW = (int)(r.right - r.left);
    int cellH = (int)(r.bottom - r.top);
    int len = (int)lround(16 * g_s);
    len = std::min(len, std::max((int)lround(10 * g_s), cellH / 2));
    len = std::min(len, std::max((int)lround(10 * g_s), cellW / 4));
    int w = std::max(3, (int)lround(3 * g_s));   // 与点线同粗（3px）
    RECT a;
    a = {r.left, r.top, r.left + len, r.top + w};
    FillRectC(dc, a, c);
    a = {r.left, r.top, r.left + w, r.top + len};
    FillRectC(dc, a, c);
    a = {r.right - len, r.top, r.right, r.top + w};
    FillRectC(dc, a, c);
    a = {r.right - w, r.top, r.right, r.top + len};
    FillRectC(dc, a, c);
    a = {r.left, r.bottom - w, r.left + len, r.bottom};
    FillRectC(dc, a, c);
    a = {r.left, r.bottom - len, r.left + w, r.bottom};
    FillRectC(dc, a, c);
    a = {r.right - len, r.bottom - w, r.right, r.bottom};
    FillRectC(dc, a, c);
    a = {r.right - w, r.bottom - len, r.right, r.bottom};
    FillRectC(dc, a, c);
}

void DrawCell(HDC dc, const CalCell& c) {
    if (!c.inRange) {
        if (c.index < 0) FrameRectC(dc, c.rc, theme::Mix(theme::Bg, theme::Border, 0.10), 1);
        return;
    }
    const bool dimCell = g_dimPath || c.isOther;
    auto col = [&](COLORREF v) { return dimCell ? theme::Mix(v, RGB(0, 0, 0), 0.5) : v; };
    COLORREF fill = col(theme::Heat(c.heat));
    FillRectC(dc, c.rc, fill);
    if (!c.hasData) {
        // 无数据：斜格栅表示（不参与热力图计算）
        DrawHatch(dc, c.rc, col(theme::Mix(theme::Border, theme::Bg, 0.45)));
    }

    COLORREF border = col(theme::Border);   // 所有线框统一用边框色
    FrameRectC(dc, c.rc, border, 1);
    if (c.isToday) {
        // 今天：向外描边的点线（缓慢移动）
        DrawDottedRect(dc, c.rc, col(theme::Border), g_dashPhase);
    }

    int h = c.rc.bottom - c.rc.top;
    int w = c.rc.right - c.rc.left;
    // 单元格文字：字体色（与填充太接近时自动翻转亮度）
    COLORREF bigColor = theme::OnKeycap(fill);
    COLORREF statColor = theme::OnKeycap(fill);
    HFONT statFont = (c.rc.right - c.rc.left) < (int)lround(130 * g_s) ? g_fonts.cellXs
                                                                         : g_fonts.cellSm;

    if (c.leftAlign) {
        RECT bigRc = {c.rc.left + (int)lround(16 * g_s), c.rc.top + (int)lround(4 * g_s),
                      c.rc.right - (int)lround(10 * g_s),
                      c.rc.top + (int)lround(4 * g_s) + (int)lround(24 * g_s)};
        DrawTextLeft(dc, c.big, bigRc, g_fonts.cell, bigColor);
        if (!c.line1.empty()) {
            RECT l1 = {bigRc.left + (int)lround(96 * g_s), c.rc.top + (int)lround(6 * g_s),
                       c.rc.right - (int)lround(10 * g_s),
                       c.rc.top + (int)lround(6 * g_s) + (int)lround(19 * g_s)};
            RECT l2 = {l1.left, l1.bottom - (int)lround(1 * g_s), l1.right,
                       l1.bottom - (int)lround(1 * g_s) + (int)lround(19 * g_s)};
            DrawTextLeft(dc, c.line1, l1, statFont, statColor);
            DrawTextLeft(dc, c.line2, l2, statFont, statColor);
        }
        if (c.isPreview) DrawCorners(dc, c.rc, col(theme::Border));   // 正在查看的日期：边框色四角框
        if (&c - g_cells.data() == g_hoverCell) {
            RECT hr = c.rc;
            InflateRect(&hr, 1, 1);
            FrameRectC(dc, hr, theme::Hot, std::max(2, (int)lround(2 * g_s)));
        }
        return;
    }

    RECT bigRc = {c.rc.left + 3, c.rc.top + (int)lround(h * 0.10), c.rc.right - 3,
                  c.rc.top + (int)lround(h * 0.10) + (int)lround(h * 0.32)};
    DrawTextC(dc, c.big, bigRc, g_fonts.cellBig, bigColor,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    if (!c.line1.empty()) {
        int lineH = (int)lround(h * 0.19);
        RECT l1 = {c.rc.left + (int)lround(7 * g_s),
                   c.rc.bottom - 2 * lineH - (int)lround(5 * g_s), c.rc.right - (int)lround(5 * g_s),
                   c.rc.bottom - lineH - (int)lround(5 * g_s)};
        RECT l2 = {l1.left, c.rc.bottom - lineH - (int)lround(5 * g_s), l1.right,
                   c.rc.bottom - (int)lround(5 * g_s)};
        DrawTextLeft(dc, c.line1, l1, statFont, statColor);
        DrawTextLeft(dc, c.line2, l2, statFont, statColor);
    }
    if (c.isPreview) DrawCorners(dc, c.rc, col(theme::Border));   // 正在查看的日期：高光色四角框
    // 悬停：在格子外侧描 2px 高光色（深色/亮色格子上都看得见）
    if (&c - g_cells.data() == g_hoverCell) {
        RECT hr = c.rc;
        InflateRect(&hr, 1, 1);
        FrameRectC(dc, hr, theme::Hot, std::max(2, (int)lround(2 * g_s)));
    }
    (void)w;
}

void DrawTotalButton(HDC dc) {
    bool hv = (g_hoverBtn == 3);
    FillRectC(dc, g_totalBtn, theme::Bg);
    FrameRectC(dc, g_totalBtn, hv ? theme::Hot : theme::Border, 1);
    DrawTextC(dc, L"总计", g_totalBtn, g_fonts.cellSm, hv ? theme::Hot : theme::Text,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    // 正在查看总计页时，同样用高光色四角框标出
    if (ui::CurrentDayKey() == 0) DrawCorners(dc, g_totalBtn, theme::Hot);
}

void PaintHeader(HDC dc) {
    std::wstring sm, big;
    if (g_view == View::Day) {
        sm = L"日历 · " + std::to_wstring(g_year) + L"年";
        big = std::to_wstring(g_month) + L"月";
    } else if (g_view == View::Month) {
        sm = L"月历";
        big = std::to_wstring(g_year) + L"年";
    } else {
        sm = L"年历";
        big = L"";
    }
    DrawTextLeft(dc, sm, g_titleSm, g_fonts.label, theme::TextDim);
    DrawTextLeft(dc, big, g_titleBig, g_fonts.title, theme::Text);

    // 上下步进按钮：▲ 上一个（月/年/上一页），▼ 下一个
    {
        bool canUp = true, canDown = true;
        if (g_view == View::Year) {
            canUp = g_yearTop > YearTopLow();
            canDown = g_yearTop < YearTopHigh();
        } else if (g_view == View::Month) {
            canUp = g_year > AllowedYearLow();
            canDown = g_year < AllowedYearHigh();
        } else {
            canUp = DayCanShift(-1);
            canDown = DayCanShift(+1);
        }
        auto drawZoom = [&](const RECT& rc, bool up, bool enabled, bool hover) {
            COLORREF brd = !enabled ? theme::Mix(theme::Border, theme::Bg, 0.6)
                                    : (hover ? theme::Hot : theme::Border);
            COLORREF txt = !enabled ? theme::Mix(theme::Text, theme::Bg, 0.6)
                                    : (hover ? theme::Hot : theme::Text);
            FillRectC(dc, rc, theme::Bg);
            FrameRectC(dc, rc, brd, 1);
            // 实心小三角
            int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
            int d = (int)lround(6 * g_s);
            POINT tri[3];
            if (up) {
                tri[0] = {cx - d, cy + d / 2};
                tri[1] = {cx + d, cy + d / 2};
                tri[2] = {cx, cy - d / 2};
            } else {
                tri[0] = {cx - d, cy - d / 2};
                tri[1] = {cx + d, cy - d / 2};
                tri[2] = {cx, cy + d / 2};
            }
            HBRUSH br = CreateSolidBrush(txt);
            HPEN pen = CreatePen(PS_SOLID, 1, txt);
            HGDIOBJ ob = SelectObject(dc, br);
            HGDIOBJ op = SelectObject(dc, pen);
            Polygon(dc, tri, 3);
            SelectObject(dc, ob);
            SelectObject(dc, op);
            DeleteObject(br);
            DeleteObject(pen);
        };
        // 回到当前查看的页：一根横杠
        {
            const RECT& rc = g_returnBtn;
            bool hv = (g_hoverBtn == 6);
            FillRectC(dc, rc, theme::Bg);
            FrameRectC(dc, rc, hv ? theme::Hot : theme::Border, 1);
            COLORREF txt = hv ? theme::Hot : theme::Text;
            int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
            int half = (int)lround(6 * g_s);
            int th = std::max(2, (int)lround(2 * g_s));
            FillRectC(dc, {cx - half, cy - th / 2, cx + half, cy - th / 2 + th}, txt);
        }
        drawZoom(g_stepUp, true, canUp, g_hoverBtn == 1);
        drawZoom(g_stepDown, false, canDown, g_hoverBtn == 2);
    }

    DrawTotalButton(dc);
}

void PaintWeek(HDC dc) {
    static const wchar_t* names[7] = {L"一", L"二", L"三", L"四", L"五", L"六", L"日"};
    for (int i = 0; i < 7; ++i) {
        DrawTextC(dc, names[i], g_weekRow[i], g_fonts.cellSm, theme::TextDim,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
}

// 相邻页是否存在（滚动边界用）
bool DayCanShift(int dir) {
    uint32_t nb = DayKeyAddDays(g_dayBase, dir * 21);
    uint32_t center = DayKeyAddDays(nb, 17);
    int idx = MonthIdxOf(center);
    return idx >= MonthIdxLow() && idx <= MonthIdxHigh();
}

bool HasNeighbor(int k) {
    if (g_view == View::Day) return DayCanShift(k > 0 ? +1 : -1);
    if (g_view == View::Month)
        return (g_year + k) >= AllowedYearLow() && (g_year + k) <= AllowedYearHigh();
    int lo = YearTopLow();
    int hi = YearTopHigh();
    int nt = std::clamp(g_yearTop + k * YEARLIST_ROWS, lo, hi);
    return nt != g_yearTop;
}

// 临时切到相邻页（k=-1/0/+1）画一格
void PaintPageCells(HDC dc, int k, int dy) {
    if (k == 0) {
        g_dimPath = false;
        SetViewportOrgEx(dc, 0, dy, nullptr);
        for (const auto& c : g_cells) DrawCell(dc, c);
        SetViewportOrgEx(dc, 0, 0, nullptr);
        return;
    }
    if (!HasNeighbor(k)) return;
    g_neighborPaint = true;
    int sm = g_month, sy = g_year, st = g_yearTop;
    if (g_view == View::Day) {
        int m = g_month + k, y = g_year;
        while (m > 12) { m -= 12; ++y; }
        while (m < 1) { m += 12; --y; }
        g_month = m;
        g_year = y;
    } else if (g_view == View::Month) {
        g_year = g_year + k;
    } else {
        g_yearTop = g_yearTop + k * YEARLIST_ROWS;
    }
    BuildContent();
    g_dimPath = true;
    SetViewportOrgEx(dc, 0, dy, nullptr);
    for (const auto& c : g_cells) DrawCell(dc, c);
    SetViewportOrgEx(dc, 0, 0, nullptr);
    g_dimPath = false;
    g_month = sm; g_year = sy; g_yearTop = st;
    g_neighborPaint = false;
    BuildContent();
}

void PaintAll(HDC dc) {
    FillRectC(dc, {0, 0, g_W, g_H}, theme::Bg);
    FrameRectC(dc, {0, 0, g_W, g_H}, theme::Border, 1);
    PaintHeader(dc);
    if (g_view == View::Day) PaintWeek(dc);

    RECT area = ScrollSlot();
    int pageH = PageSpan();
    int sc = (int)lround(g_scroll);
    int save = SaveDC(dc);
    IntersectClipRect(dc, area.left, area.top, area.right, area.bottom);
    if (g_view == View::Day) {
        PaintPageCells(dc, 0, -sc);   // 连续日历：9 行已经覆盖上下各 3 行
    } else {
        // 始终画上一页/下一页（超出可视区会被裁掉），滚动与动画都不会出现空缺
        PaintPageCells(dc, -1, -pageH - sc);
        PaintPageCells(dc, +1, pageH - sc);
        PaintPageCells(dc, 0, -sc);
    }
    RestoreDC(dc, save);
}

// ---------------- 交互 ----------------
void ApplyLayerAlpha(int alpha) {
    if (!g_hwnd) return;
    LONG_PTR ex = GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE);
    if (!(ex & WS_EX_LAYERED)) SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
    SetLayeredWindowAttributes(g_hwnd, 0, (BYTE)std::clamp(alpha, 0, 255), LWA_ALPHA);
}

void StartDrop(bool closing) {
    if (!g_hwnd) return;
    RECT r{};
    GetWindowRect(g_hwnd, &r);
    g_drop.x = r.left;
    g_drop.y = r.top;
    g_drop.w = r.right - r.left;
    g_drop.h = r.bottom - r.top;
    g_drop.active = true;
    g_drop.closing = closing;
    g_drop.start = GetTickCount64();
    if (!closing) ApplyLayerAlpha(0);
    SetTimer(g_hwnd, 5, 16, nullptr);
}

void TickDrop() {
    if (!g_hwnd || !g_drop.active) return;
    double t = (double)(GetTickCount64() - g_drop.start) / kDropMs;
    if (t > 1.0) t = 1.0;
    int slide = (int)lround(22 * g_s);
    if (!g_drop.closing) {
        double u = 1.0 - t;
        double e = 1.0 - u * u * u;                       // 三次减速
        int y = g_drop.y - slide + (int)lround(slide * e);
        SetWindowPos(g_hwnd, HWND_TOPMOST, g_drop.x, y, g_drop.w, g_drop.h, SWP_NOACTIVATE);
        ApplyLayerAlpha((int)lround(t * 255));            // 不透明度线性增加
        if (t >= 1.0) {
            g_drop.active = false;
            KillTimer(g_hwnd, 5);
            ApplyLayerAlpha(255);
        }
    } else {
        double e = t * t;                                 // 向上加速
        int y = g_drop.y - (int)lround(slide * e);
        SetWindowPos(g_hwnd, HWND_TOPMOST, g_drop.x, y, g_drop.w, g_drop.h, SWP_NOACTIVATE);
        ApplyLayerAlpha((int)lround((1.0 - t) * 255));    // 淡出
        if (t >= 1.0) {
            g_drop.active = false;
            KillTimer(g_hwnd, 5);
            ShowWindow(g_hwnd, SW_HIDE);
        }
    }
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void CloseInternal() {
    g_shown = false;
    if (!g_hwnd) return;
    KillTimer(g_hwnd, 3);
    KillTimer(g_hwnd, 4);
    KillTimer(g_hwnd, 6);
    FreeAnim();
    ResetScroll();
    if (IsWindowVisible(g_hwnd) && !(g_drop.active && g_drop.closing)) {
        StartDrop(true);      // 向上加速 + 淡出，动画结束再隐藏
    }
}

// ---- 动画基础设施 ----
bool AnimActive() { return g_anim.kind != AnimKind::None && g_anim.prev != nullptr; }

void FreeAnim() {
    if (g_anim.prev) {
        DeleteObject(g_anim.prev);
        g_anim.prev = nullptr;
    }
    g_anim.kind = AnimKind::None;
}

// 把当前窗口画面抓下来作为"旧画面"，供动画使用
bool CapturePrev(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return false;
    HDC wdc = GetDC(hwnd);
    HDC mdc = CreateCompatibleDC(wdc);
    if (g_anim.prev) DeleteObject(g_anim.prev);
    g_anim.prev = CreateCompatibleBitmap(wdc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(mdc, g_anim.prev);
    BitBlt(mdc, 0, 0, rc.right, rc.bottom, wdc, 0, 0, SRCCOPY);
    SelectObject(mdc, old);
    DeleteDC(mdc);
    ReleaseDC(hwnd, wdc);
    g_anim.w = rc.right;
    g_anim.h = rc.bottom;
    return true;
}

void StartAnim(AnimKind kind, int dir) {
    g_anim.kind = kind;
    g_anim.dir = dir;
    g_anim.start = GetTickCount64();
    if (g_hwnd) SetTimer(g_hwnd, 3, 15, nullptr);
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

// 缩放 + 常量透明度合成（AlphaBlend，缩放用 HALFTONE 平滑）
// 注意：源必须用 DC 传入，不能传已经选进别的 DC 的 HBITMAP
void DrawScaledAlpha(HDC dst, HDC srcDc, int w, int h, double scale, double alpha) {
    if (!srcDc || alpha <= 0.002 || w <= 0 || h <= 0) return;
    int sw = std::max(1, (int)lround(w * scale));
    int sh = std::max(1, (int)lround(h * scale));
    HDC mdc = CreateCompatibleDC(dst);
    HBITMAP tmp = CreateCompatibleBitmap(dst, sw, sh);
    HGDIOBJ to = SelectObject(mdc, tmp);
    SetStretchBltMode(mdc, HALFTONE);
    SetBrushOrgEx(mdc, 0, 0, nullptr);
    StretchBlt(mdc, 0, 0, sw, sh, srcDc, 0, 0, w, h, SRCCOPY);

    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = (BYTE)std::clamp((int)lround(alpha * 255.0), 0, 255);
    int dx = (w - sw) / 2, dy = (h - sh) / 2;
    if (!AlphaBlend(dst, dx, dy, sw, sh, mdc, 0, 0, sw, sh, bf)) {
        // 没有 msimg32 或格式不支持时退化为直接拉伸（至少不空白）
        StretchBlt(dst, dx, dy, sw, sh, mdc, 0, 0, sw, sh, SRCCOPY);
    }

    SelectObject(mdc, to);
    DeleteObject(tmp);
    DeleteDC(mdc);
}

// ---- 时间步进：日视图翻月 / 月视图翻年 / 年历翻页，带上下滑动 ----
void StepMonth(int delta) {
    int idx = g_year * 12 + (g_month - 1) + delta;
    idx = std::clamp(idx, MonthIdxLow(), MonthIdxHigh());
    if (idx == g_year * 12 + (g_month - 1)) return;      // 已到边界
    ResetScroll();
    bool ok = g_hwnd && CapturePrev(g_hwnd);
    g_year = idx / 12;
    g_month = idx % 12 + 1;
    if (g_view == View::Day) ResetDayBase();
    BuildContent();
    if (ok) StartAnim(AnimKind::Slide, delta > 0 ? +1 : -1);
    else if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

void StepYear(int delta) {
    ResetScroll();
    int next = std::clamp(g_year + delta, AllowedYearLow(), AllowedYearHigh());
    if (next == g_year) return;
    bool ok = g_hwnd && CapturePrev(g_hwnd);
    g_year = next;
    BuildContent();
    if (ok) StartAnim(AnimKind::Slide, delta > 0 ? +1 : -1);
    else if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

void StepYearPage(int delta) {
    ResetScroll();
    int lo = YearTopLow();
    int hi = YearTopHigh();
    int next = std::clamp(g_yearTop + delta * YEARLIST_ROWS, lo, hi);
    if (next == g_yearTop) return;
    bool ok = g_hwnd && CapturePrev(g_hwnd);
    g_yearTop = next;
    BuildContent();
    if (ok) StartAnim(AnimKind::Slide, delta > 0 ? -1 : +1);
    else if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

// 统一入口：+1 = 下一个（月/年/下一页），-1 = 上一个
void StepBy(int delta) {
    if (delta == 0) return;
    if (g_view == View::Day) StepMonth(delta);
    else if (g_view == View::Month) StepYear(delta);
    else StepYearPage(delta);
}

// 日视图到边界后：把窗口对齐到整月（用滚动偏移过渡，画面不跳变）
void SnapDayToMonthGrid() {
    if (g_view != View::Day || !g_hwnd) return;
    uint32_t first = MakeDayKey(g_year, g_month, 1);
    int firstDow = WeekdayMon(g_year, g_month, 1);
    g_dayBase = DayKeyAddDays(first, -firstDow);   // 对齐到含 1 号的那一周
    ResetScroll();
    BuildContent();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// 把当前视图状态夹回合法范围；返回是否发生夹紧（用于越界后动画回到边界）
bool ClampView() {
    bool changed = false;
    if (g_view == View::Day) {
        int idx = g_year * 12 + (g_month - 1);
        int cl = std::clamp(idx, MonthIdxLow(), MonthIdxHigh());
        if (cl != idx) {
            g_year = cl / 12;
            g_month = cl % 12 + 1;
            ResetDayBase();
            changed = true;
        }
    } else if (g_view == View::Month) {
        int cl = std::clamp(g_year, AllowedYearLow(), AllowedYearHigh());
        if (cl != g_year) {
            g_year = cl;
            changed = true;
        }
    } else {
        int cl = std::clamp(g_yearTop, YearTopLow(), YearTopHigh());
        if (cl != g_yearTop) {
            g_yearTop = cl;
            changed = true;
        }
    }
    return changed;
}

// 回到“当前查看的页”：把视图对齐到主界面正在查看的日期所在周期
void ReturnToView() {
    uint32_t cur = ui::CurrentDayKey();
    if (cur == 0) cur = store::TodayKey();
    int y = 0, m = 0, d = 0;
    SplitDayKey(cur, y, m, d);
    ResetScroll();
    if (g_view == View::Day) {
        g_year = y;
        g_month = m;
        ResetDayBase();
    } else if (g_view == View::Month) {
        g_year = y;
    } else {
        g_yearTop = std::clamp(y + 3, YearTopLow(), YearTopHigh());
    }
    BuildContent();
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---- 层级切换：缩放 + 淡入淡出（Day ↔ Month ↔ Year） ----
void SwitchViewAnimated(View v) {
    if (v == g_view || !g_hwnd) return;
    ResetScroll();
    bool ok = CapturePrev(g_hwnd);
    int dir = (static_cast<int>(v) > static_cast<int>(g_view)) ? +1 : -1; // +1 往外看
    if (v == View::Year) {
        g_yearTop = std::clamp(g_year + 3, YearTopLow(), YearTopHigh());
    }
    g_view = v;
    if (v == View::Day) ResetDayBase();
    BuildContent();
    if (ok) StartAnim(AnimKind::ScaleFade, dir);
    else InvalidateRect(g_hwnd, nullptr, FALSE);
}

void ResetScroll() {
    g_scroll = 0.0;
    g_scrollTarget = 0.0;
    if (g_hwnd) KillTimer(g_hwnd, 6);
}

// 不动画地翻到上/下一页（滚轮越过半数时用）；越界返回 false
bool StepPageSilent(int delta) {
    if (g_view == View::Day) {
        int m = g_month + delta, y = g_year;
        while (m > 12) { m -= 12; ++y; }
        while (m < 1) { m += 12; --y; }
        if (y < MIN_YEAR) return false;
        g_month = m;
        g_year = y;
    } else if (g_view == View::Month) {
        if (g_year + delta < MIN_YEAR) return false;
        g_year += delta;
    } else {
        int lo = YearTopLow();
        int hi = YearTopHigh();
        int nt = std::clamp(g_yearTop + delta * YEARLIST_ROWS, lo, hi);
        if (nt == g_yearTop) return false;
        g_yearTop = nt;
    }
    BuildContent();
    return true;
}

// 滚轮：平滑逼近目标偏移，越过半页时切换当前页（多数原则）
void TickScroll() {
    if (!g_hwnd) return;
    double pageH = PageSpan();
    double d = g_scrollTarget - g_scroll;
    g_scroll += d * 0.30;
    if (std::abs(g_scrollTarget - g_scroll) < 0.5) g_scroll = g_scrollTarget;

    // 偏移上限：不超过缓冲；到达边界时该方向直接归零，避免露空白/越界
    {
        double upLim = PageHeight() * 0.5;
        double dnLim = PageHeight() * 0.5;
        if (g_view == View::Day) {
            upLim = dnLim = (double)RowStride() * kDayPadRows;
            if (!DayCanShift(-1)) upLim = 0.0;
            if (!DayCanShift(+1)) dnLim = 0.0;
        } else {
            if (!HasNeighbor(-1)) upLim = 0.0;
            if (!HasNeighbor(+1)) dnLim = 0.0;
        }
        g_scroll = std::clamp(g_scroll, -upLim, dnLim);
        g_scrollTarget = std::clamp(g_scrollTarget, -upLim, dnLim);
    }

    if (g_view == View::Day) {
        double thr = (double)RowStride() * kDayPadRows;
        while (g_scroll >= thr && DayCanShift(+1)) {
            g_dayBase = DayKeyAddDays(g_dayBase, 21);
            SyncDayHeader();
            BuildContent();
            g_scroll -= thr;
            g_scrollTarget -= thr;
        }
        while (g_scroll <= -thr && DayCanShift(-1)) {
            g_dayBase = DayKeyAddDays(g_dayBase, -21);
            SyncDayHeader();
            BuildContent();
            g_scroll += thr;
            g_scrollTarget += thr;
        }
    } else {
        if (g_scroll > 0 && !HasNeighbor(+1)) g_scrollTarget = std::min(g_scrollTarget, 0.0);
        if (g_scroll < 0 && !HasNeighbor(-1)) g_scrollTarget = std::max(g_scrollTarget, 0.0);
        while (g_scroll >= pageH * 0.5 && StepPageSilent(+1)) {
            g_scroll -= pageH;
            g_scrollTarget -= pageH;
        }
        while (g_scroll <= -pageH * 0.5 && StepPageSilent(-1)) {
            g_scroll += pageH;
            g_scrollTarget += pageH;
        }
    }
    InvalidateRect(g_hwnd, nullptr, FALSE);
    if (std::abs(g_scroll - g_scrollTarget) < 0.5) KillTimer(g_hwnd, 6);
}

void GotoTotal() {
    CloseInternal();
    ui::GoToDay(0);
}

// 该格子是否允许进入
bool CellClickable(const CalCell& c) {
    if (g_view == View::Day) {
        return c.hasData && DayKeyDiff(c.dayKey, store::TodayKey()) <= 0;
    }
    if (g_view == View::Month) {
        int idx = g_year * 12 + (c.index - 1);
        return idx >= MonthIdxLow() && idx <= MonthIdxHigh();
    }
    return c.index >= AllowedYearLow() && c.index <= AllowedYearHigh();
}

int HitCell(POINT pt) {
    RECT area = ScrollSlot();
    if (!PtInRect(&area, pt)) return -1;          // 可视区外一律不响应
    int sc = (int)lround(g_scroll);
    for (int i = 0; i < (int)g_cells.size(); ++i) {
        const CalCell& c = g_cells[i];
        if (c.index < 0 || !c.inRange) continue;
        RECT on = {c.rc.left, c.rc.top - sc, c.rc.right, c.rc.bottom - sc};
        RECT inter{};
        if (!IntersectRect(&inter, &on, &area)) continue;   // 被裁掉的格子不可点
        RECT q = {pt.x, pt.y, pt.x + 1, pt.y + 1};
        if (IntersectRect(&inter, &on, &q)) return i;
    }
    return -1;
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
            CreateFonts(g_fonts, DpiOf(hwnd));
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
                if (!AnimActive()) {
                    // 普通帧：一次 BitBlt，避免闪烁
                    BitBlt(dc, 0, 0, bb.w, bb.h, bb.dc, 0, 0, SRCCOPY);
                } else {
                    // 动画帧：先把整帧合成到离屏，再一次 BitBlt
                    HDC off = CreateCompatibleDC(dc);
                    HBITMAP ob = CreateCompatibleBitmap(dc, bb.w, bb.h);
                    HGDIOBJ oo = SelectObject(off, ob);
                    double t = (double)(GetTickCount64() - g_anim.start) / Anim::kDuration;
                    if (t > 1.0) t = 1.0;
                    double u = 1.0 - t;
                    double e = 1.0 - u * u * u;   // 位移/缩放用三次缓出，透明度线性
                    if (g_anim.kind == AnimKind::Slide) {
                        int offY = (int)lround(g_anim.dir * g_anim.h * e);
                        HDC mdc = CreateCompatibleDC(off);
                        HGDIOBJ old = SelectObject(mdc, g_anim.prev);
                        BitBlt(off, 0, -offY, g_anim.w, g_anim.h, mdc, 0, 0, SRCCOPY);
                        SelectObject(mdc, old);
                        DeleteDC(mdc);
                        BitBlt(off, 0, g_anim.dir * g_anim.h - offY, bb.w, bb.h, bb.dc, 0, 0, SRCCOPY);
                    } else {
                        FillRectC(off, {0, 0, bb.w, bb.h}, theme::Bg);
                        const double k = 0.12;
                        double sOld = 1.0 - g_anim.dir * k * e;
                        double sNew = 1.0 - g_anim.dir * k * (1.0 - e);
                        {
                            HDC odc = CreateCompatibleDC(off);
                            HGDIOBJ o = SelectObject(odc, g_anim.prev);
                            DrawScaledAlpha(off, odc, g_anim.w, g_anim.h, sOld, 1.0 - t);
                            SelectObject(odc, o);
                            DeleteDC(odc);
                        }
                        DrawScaledAlpha(off, bb.dc, bb.w, bb.h, sNew, t);
                    }
                    BitBlt(dc, 0, 0, bb.w, bb.h, off, 0, 0, SRCCOPY);
                    SelectObject(off, oo);
                    DeleteObject(ob);
                    DeleteDC(off);
                }
                bb.End();
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_TIMER:
            if (wParam == 3) {
                if (GetTickCount64() - g_anim.start >= (ULONGLONG)Anim::kDuration) {
                    KillTimer(hwnd, 3);
                    FreeAnim();
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (wParam == 4) {   // 今天点线缓慢移动
                g_dashPhase = (g_dashPhase + 1) % 100000;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (wParam == 6) {   // 滚轮平滑滚动
                TickScroll();
                return 0;
            }
            if (wParam == 5) {   // 打开/关闭下拉动画
                TickDrop();
                return 0;
            }
            break;
        case WM_MOUSEWHEEL: {
            // 滚轮：平滑滚动，显示相邻页；越过半页才切换当前页
            double step = (g_view == View::Day) ? (double)RowStride() : PageSpan() * 0.34;
            int dir = (GET_WHEEL_DELTA_WPARAM(wParam) > 0) ? -1 : +1;
            if (g_view != View::Day) {
                // 到边界：不再允许往那个方向滚，避免露出空白
                if (dir > 0 && !HasNeighbor(+1)) {
                    g_scrollTarget = std::min(g_scrollTarget, 0.0);
                    SetTimer(hwnd, 6, 16, nullptr);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (dir < 0 && !HasNeighbor(-1)) {
                    g_scrollTarget = std::max(g_scrollTarget, 0.0);
                    SetTimer(hwnd, 6, 16, nullptr);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            } else {
                // 日视图：已经到边界还继续滚 → 对齐到整月并滑回
                if (dir > 0 && !DayCanShift(+1)) { SnapDayToMonthGrid(); return 0; }
                if (dir < 0 && !DayCanShift(-1)) { SnapDayToMonthGrid(); return 0; }
            }
            g_scrollTarget += (dir > 0 ? step : -step);
            SetTimer(hwnd, 6, 16, nullptr);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && g_shown) CloseInternal();
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                CloseInternal();
                return 0;
            }
            if (wParam == VK_UP || wParam == VK_LEFT) { StepBy(-1); return 0; }
            if (wParam == VK_DOWN || wParam == VK_RIGHT) { StepBy(+1); return 0; }
            break;
        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            bool hand = PtInRect(&g_totalBtn, pt) != FALSE;
            if (PtInRect(&g_stepUp, pt) || PtInRect(&g_stepDown, pt)) hand = true;
            if (g_view != View::Year) {
                if (PtInRect(&g_titleSm, pt) || PtInRect(&g_titleBig, pt)) hand = true;
            }
            int btn = 0;
            if (PtInRect(&g_stepUp, pt)) btn = 1;
            else if (PtInRect(&g_stepDown, pt)) btn = 2;
            else if (PtInRect(&g_totalBtn, pt)) btn = 3;
            else if (PtInRect(&g_returnBtn, pt)) btn = 6;
            if (btn != g_hoverBtn) {
                g_hoverBtn = btn;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            int hit = HitCell(pt);
            if (hit >= 0 && CellClickable(g_cells[hit])) hand = true;
            if (hit != g_hoverCell) {
                g_hoverCell = hit;
                InvalidateRect(hwnd, nullptr, FALSE);
                TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
            }
            SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_MOUSELEAVE:
            if (g_hoverCell != -1 || g_hoverBtn != 0) {
                g_hoverCell = -1;
                g_hoverBtn = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_totalBtn, pt)) {
                GotoTotal();
                return 0;
            }
            if (PtInRect(&g_returnBtn, pt)) { ReturnToView(); return 0; }
            if (PtInRect(&g_stepUp, pt)) { StepBy(-1); return 0; }
            if (PtInRect(&g_stepDown, pt)) { StepBy(+1); return 0; }
            // 标题：往上一层（日 → 月历 → 年历）
            if (g_view != View::Year && PtInRect(&g_titleSm, pt)) {
                SwitchViewAnimated(g_view == View::Day ? View::Month : View::Year);
                return 0;
            }
            if (PtInRect(&g_titleBig, pt)) {
                if (g_view == View::Day) { SwitchViewAnimated(View::Month); return 0; }
                if (g_view == View::Month) { SwitchViewAnimated(View::Year); return 0; }
            }
            int hit = HitCell(pt);
            if (hit < 0) return 0;
            {
                const CalCell& c = g_cells[hit];
                if (!CellClickable(c)) return 0;             // 不允许的日/月/年：点了没反应
                if (g_view == View::Day) {
                    CloseInternal();
                    ui::GoToDay(c.dayKey);
                    return 0;
                }
                if (g_view == View::Month) {
                    g_month = c.index;
                    ResetScroll();
                    ResetDayBase();
                    SwitchViewAnimated(View::Day);
                    return 0;
                }
                g_year = c.index;
                g_yearTop = std::clamp(g_yearTop, YearTopLow(), YearTopHigh());
                SwitchViewAnimated(View::Month);
                return 0;
            }
        }
        case WM_DESTROY:
            KillTimer(hwnd, 3);
            KillTimer(hwnd, 4);
            KillTimer(hwnd, 5);
            KillTimer(hwnd, 6);
            FreeAnim();
            DestroyFonts(g_fonts);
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
    wc.lpszClassName = APP_CLASS_CAL;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
}

void Open(HWND owner, uint32_t dayKey) {
    g_owner = owner;
    int y, m, d;
    if (dayKey == 0) dayKey = store::TodayKey();
    SplitDayKey(dayKey, y, m, d);
    g_year = y;
    g_month = m;
    g_view = View::Day;
    g_shown = true;

    if (!g_hwnd) {
        g_hwnd = CreateWindowExW(WS_EX_TOPMOST, APP_CLASS_CAL, L"",
                                 kWinStyle, 0, 0, 800, 600, owner, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
    }
    if (!g_hwnd) return;
    appicon::ApplyToWindow(g_hwnd);
    g_dpi = DpiOf(g_hwnd);
    g_s = g_dpi / 96.0;
    CreateFonts(g_fonts, g_dpi);
    ComputeSize();
    ResetDayBase();
    BuildContent();
    PositionWindow();
    ShowWindow(g_hwnd, SW_SHOW);
    ApplyLayerAlpha(0);
    StartDrop(false);            // 下拉展开：200ms 三次减速 + 淡入
    SetTimer(g_hwnd, 4, 80, nullptr);   // 今天点线缓慢移动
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
    SetFocus(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void Close() { CloseInternal(); }

bool IsOpen() { return g_shown; }

} // namespace calendar
