#include "ui/calendar.h"

#include "app/app.h"
#include "core/config.h"
#include "store/store.h"
#include "ui/theme.h"
#include "ui/ui.h"
#include "core/util.h"

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

namespace calendar {
namespace {

enum class View { Day, Month, Year }; // 日历 / 月历 / 年历

struct CalCell {
    RECT         rc = {};
    int          index = -1;
    bool         inRange = false;
    bool         isToday = false;
    bool         isPreview = false;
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

RECT g_prev = {}, g_next = {}, g_titleSm = {}, g_titleBig = {}, g_listUp = {}, g_listDown = {},
     g_totalBtn = {};
std::vector<CalCell> g_cells;
RECT g_weekRow[7] = {};
RECT g_stepUp = {}, g_stepDown = {};   // 上下步进按钮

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
void FreeAnim();   // 前置声明（CloseInternal 先用到）
bool g_shown = false;

constexpr int YEARLIST_ROWS = 8;
constexpr int MIN_YEAR = 1990;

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

void FillHeat(std::vector<CalCell>& cells) {
    double maxK = 0, maxD = 0, maxC = 0;
    for (auto& c : cells) {
        if (!c.inRange) continue;
        maxK = std::max(maxK, (double)c.keys);
        maxD = std::max(maxD, c.moveM);
        maxC = std::max(maxC, (double)c.clicks);
    }
    for (auto& c : cells) {
        if (!c.inRange) {
            c.heat = 0;
            c.hasData = false;
            c.line1.clear();
            c.line2.clear();
            continue;
        }
        double nk = maxK > 0 ? (double)c.keys / maxK : 0.0;
        double nd = maxD > 0 ? c.moveM / maxD : 0.0;
        double nc = maxC > 0 ? (double)c.clicks / maxC : 0.0;
        double score = 0.6 * nk + 0.2 * nd + 0.2 * nc;
        c.hasData = (c.keys + c.clicks) > 0 || c.moveM > 0;
        if (!c.hasData) score = 0;
        c.heat = std::pow(std::clamp(score, 0.0, 1.0), 0.55);
        if (!c.hasData) {
            c.line1.clear();
            c.line2.clear();
        }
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
    int totalW = (int)lround(76 * g_s);
    g_totalBtn = {g_next.left - (int)lround(12 * g_s) - totalW, g_prev.top,
                  g_next.left - (int)lround(12 * g_s), g_prev.bottom};
    {
        int zw = (int)lround(26 * g_s);
        int zy = g_prev.top + ((g_prev.bottom - g_prev.top) - zw) / 2;
        int zx = g_totalBtn.left - (int)lround(12 * g_s) - zw * 2 - (int)lround(6 * g_s);
        g_stepUp   = {zx, zy, zx + zw, zy + zw};
        g_stepDown = {zx + zw + (int)lround(6 * g_s), zy, zx + zw * 2 + (int)lround(6 * g_s), zy + zw};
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
        for (int r = 0; r < 6; ++r) {
            for (int c = 0; c < 7; ++c) {
                CalCell cell;
                int x = x0 + c * (side + gap);
                int y = y0 + r * (side + gap);
                cell.rc = {x, y, x + side, y + side};
                g_cells.push_back(cell);
            }
        }
    } else if (g_view == View::Month) {
        int gap = (int)lround(10 * g_s);
        int side = std::min((cw - 3 * gap) / 4, (ch - 2 * gap) / 3);
        side = std::min(side, (int)lround(150 * g_s));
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
        int btnH = (int)lround(34 * g_s);
        int listTop = cy0 + (int)lround(8 * g_s);
        g_listUp = {cx0, listTop, cx0 + cw, listTop + btnH};
        g_listDown = {cx0, g_H - pad - btnH - (int)lround(8 * g_s), cx0 + cw,
                      g_H - pad - (int)lround(8 * g_s)};
        int top = g_listUp.bottom + (int)lround(8 * g_s);
        int availH = g_listDown.top - top - (int)lround(8 * g_s);
        int gap = (int)lround(4 * g_s);
        int rowH = (availH - (YEARLIST_ROWS - 1) * gap) / YEARLIST_ROWS;
        rowH = std::max(rowH, (int)lround(30 * g_s));
        for (int r = 0; r < YEARLIST_ROWS; ++r) {
            CalCell cell;
            int y = top + r * (rowH + gap);
            cell.rc = {cx0, y, cx0 + cw, y + rowH};
            g_cells.push_back(cell);
        }
    }
}

void BuildDayCells() {
    int firstDow = WeekdayMon(g_year, g_month, 1);
    int dim = DaysInMonth(g_year, g_month);
    uint32_t today = store::TodayKey();
    uint32_t preview = ui::CurrentDayKey();

    for (int i = 0; i < (int)g_cells.size(); ++i) {
        CalCell& c = g_cells[i];
        int dayNo = i - firstDow + 1;
        if (dayNo < 1 || dayNo > dim) {
            c.index = -1;
            c.inRange = false;
            continue;
        }
        c.index = dayNo;
        c.inRange = true;
        uint32_t key = MakeDayKey(g_year, g_month, dayNo);
        DaySummary s = store::Summary(key);
        c.keys = s.keys;
        c.clicks = s.clicks;
        c.moveM = s.moveM;
        c.isToday = (key == today);
        c.isPreview = (preview != 0 && key == preview);
        c.big = std::to_wstring(dayNo);
        bool future = DayKeyDiff(key, today) > 0;
        c.line1 = future ? std::wstring() : CellLine1(c.keys);
        c.line2 = future ? std::wstring() : CellLine2(c.moveM, c.clicks);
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
        int year = g_yearTop - i;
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
    ComputeLayout();
    switch (g_view) {
        case View::Day: BuildDayCells(); break;
        case View::Month: BuildMonthCells(); break;
        case View::Year: BuildYearCells(); break;
    }
}

void PositionWindow() {
    RECT d = ui::DateButtonScreenRect();
    RECT target = {0, 0, g_W, g_H};
    int x = d.left;
    int y = d.bottom + (int)lround(6 * g_s);

    HMONITOR mon = MonitorFromPoint({x, y}, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    RECT work = mi.rcWork;
    if (x + g_W > work.right - 8) x = work.right - g_W - 8;
    if (x < work.left + 8) x = work.left + 8;
    if (y + g_H > work.bottom - 8) y = work.bottom - g_H - 8;
    if (y < work.top + 8) y = work.top + 8;
    target.left = x;
    target.top = y;
    SetWindowPos(g_hwnd, HWND_TOP, x, y, g_W, g_H, SWP_NOACTIVATE);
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
void DrawCorners(HDC dc, const RECT& r, COLORREF c) {
    int len = std::max((int)lround(10 * g_s), (int)(r.right - r.left) / 4);
    int w = std::max(2, (int)lround(2 * g_s));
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
    COLORREF fill = theme::Heat(c.heat);
    FillRectC(dc, c.rc, fill);

    COLORREF border = theme::Border;   // 所有线框统一用边框色
    int borderW = 1;
    if (c.isToday) {
        // 今天：边框色加粗到 3px（与普通 1px 区分；颜色仍守“线框=边框色”）
        borderW = std::max(2, (int)lround(3 * g_s));
    }
    FrameRectC(dc, c.rc, border, borderW);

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
        if (c.isPreview) DrawCorners(dc, c.rc, theme::Hot);   // 正在查看的日期：高光色四角框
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
    if (c.isPreview) DrawCorners(dc, c.rc, theme::Hot);   // 正在查看的日期：高光色四角框
    (void)w;
}

void DrawTotalButton(HDC dc) {
    FillRectC(dc, g_totalBtn, theme::Bg);
    FrameRectC(dc, g_totalBtn, theme::Border, 1);
    DrawTextC(dc, L"总计", g_totalBtn, g_fonts.cellSm, theme::Text,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    // 正在查看总计页时，同样用高光色四角框标出
    if (ui::CurrentDayKey() == 0) DrawCorners(dc, g_totalBtn, theme::Hot);
}

void PaintHeader(HDC dc) {
    std::wstring sm, big;
    if (g_view == View::Day) {
        sm = L"日历 · " + std::to_wstring(g_year) + L"年";
        big = std::to_wstring(g_month) + L"月";
        DrawArrow(dc, g_prev, true, theme::Text);
        DrawArrow(dc, g_next, false, theme::Text);
    } else if (g_view == View::Month) {
        sm = L"月历";
        big = std::to_wstring(g_year) + L"年";
        DrawArrow(dc, g_prev, true, theme::Text);
        DrawArrow(dc, g_next, false, theme::Text);
    } else {
        sm = L"年历";
        big = L"";
    }
    DrawTextLeft(dc, sm, g_titleSm, g_fonts.label, theme::TextDim);
    DrawTextLeft(dc, big, g_titleBig, g_fonts.title, theme::Text);

    // 上下步进按钮：▲ 上一个（月/年/上一页），▼ 下一个
    {
        const int lo = MIN_YEAR + YEARLIST_ROWS - 1;
        const int hi = std::max(lo, CurrentYear());
        bool canUp = true, canDown = true;
        if (g_view == View::Year) {
            canUp = g_yearTop > lo;
            canDown = g_yearTop < hi;
        } else if (g_view == View::Month) {
            canUp = g_year > MIN_YEAR;
        }
        auto drawZoom = [&](const RECT& rc, bool up, bool enabled) {
            FillRectC(dc, rc, theme::Bg);
            FrameRectC(dc, rc, enabled ? theme::Border : theme::Mix(theme::Border, theme::Bg, 0.6), 1);
            int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
            int d = (int)lround(5 * g_s);
            int w = std::max(1, (int)lround(2 * g_s));
            HPEN pen = CreatePen(PS_SOLID, w, enabled ? theme::Text : theme::Mix(theme::Text, theme::Bg, 0.6));
            HGDIOBJ oldPen = SelectObject(dc, pen);
            if (up) {
                MoveToEx(dc, cx - d, cy + d / 2, nullptr);
                LineTo(dc, cx, cy - d / 2);
                LineTo(dc, cx + d, cy + d / 2);
            } else {
                MoveToEx(dc, cx - d, cy - d / 2, nullptr);
                LineTo(dc, cx, cy + d / 2);
                LineTo(dc, cx + d, cy - d / 2);
            }
            SelectObject(dc, oldPen);
            DeleteObject(pen);
        };
        drawZoom(g_stepUp, true, canUp);
        drawZoom(g_stepDown, false, canDown);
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

void PaintPaging(HDC dc, const RECT& rc, bool up) {
    FillRectC(dc, rc, theme::Mix(theme::Bg, theme::Primary, 0.35));
    FrameRectC(dc, rc, theme::Border, 1);
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int d = (int)lround(5 * g_s);
    int w = std::max(1, (int)lround(2 * g_s));
    HPEN pen = CreatePen(PS_SOLID, w, theme::Text);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    if (up) {
        MoveToEx(dc, cx - d, cy + d / 2, nullptr);
        LineTo(dc, cx, cy - d / 2);
        LineTo(dc, cx + d, cy + d / 2);
    } else {
        MoveToEx(dc, cx - d, cy - d / 2, nullptr);
        LineTo(dc, cx, cy + d / 2);
        LineTo(dc, cx + d, cy - d / 2);
    }
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

void PaintAll(HDC dc) {
    FillRectC(dc, {0, 0, g_W, g_H}, theme::Bg);
    FrameRectC(dc, {0, 0, g_W, g_H}, theme::Border, 1);
    PaintHeader(dc);
    if (g_view == View::Day) PaintWeek(dc);
    if (g_view == View::Year) {
        PaintPaging(dc, g_listUp, true);
        PaintPaging(dc, g_listDown, false);
    }
    for (const auto& c : g_cells) DrawCell(dc, c);
}

// ---------------- 交互 ----------------
void CloseInternal() {
    g_shown = false;
    if (g_hwnd) {
        KillTimer(g_hwnd, 3);
        FreeAnim();
        ShowWindow(g_hwnd, SW_HIDE);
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
    bool ok = g_hwnd && CapturePrev(g_hwnd);
    g_month += delta;
    while (g_month > 12) { g_month -= 12; g_year++; }
    while (g_month < 1) { g_month += 12; g_year--; }
    BuildContent();
    if (ok) StartAnim(AnimKind::Slide, delta > 0 ? +1 : -1);
    else if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

void StepYear(int delta) {
    int next = std::max(MIN_YEAR, g_year + delta);
    if (next == g_year) return;
    bool ok = g_hwnd && CapturePrev(g_hwnd);
    g_year = next;
    BuildContent();
    if (ok) StartAnim(AnimKind::Slide, delta > 0 ? +1 : -1);
    else if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

void StepYearPage(int delta) {
    int lo = MIN_YEAR + YEARLIST_ROWS - 1;
    int hi = std::max(lo, CurrentYear());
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

// ---- 层级切换：缩放 + 淡入淡出（Day ↔ Month ↔ Year） ----
void SwitchViewAnimated(View v) {
    if (v == g_view || !g_hwnd) return;
    bool ok = CapturePrev(g_hwnd);
    int dir = (static_cast<int>(v) > static_cast<int>(g_view)) ? +1 : -1; // +1 往外看
    if (v == View::Year) {
        int cur = CurrentYear();
        g_yearTop = std::clamp(g_year + 3, MIN_YEAR + YEARLIST_ROWS - 1,
                               std::max(MIN_YEAR + YEARLIST_ROWS - 1, cur));
    }
    g_view = v;
    BuildContent();
    if (ok) StartAnim(AnimKind::ScaleFade, dir);
    else InvalidateRect(g_hwnd, nullptr, FALSE);
}

void GotoTotal() {
    CloseInternal();
    ui::GoToDay(0);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
            COLORREF bc = theme::Primary;
            DwmSetWindowAttribute(hwnd, 34, &bc, sizeof(bc));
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
                if (AnimActive()) {
                    double t = (double)(GetTickCount64() - g_anim.start) / Anim::kDuration;
                    if (t > 1.0) t = 1.0;
                    double u = 1.0 - t;
                    double e = 1.0 - u * u * u;   // 位移/缩放用三次缓出，透明度线性
                    if (g_anim.kind == AnimKind::Slide) {
                        int off = (int)lround(g_anim.dir * g_anim.h * e);
                        HDC mdc = CreateCompatibleDC(dc);
                        HGDIOBJ old = SelectObject(mdc, g_anim.prev);
                        BitBlt(dc, 0, -off, g_anim.w, g_anim.h, mdc, 0, 0, SRCCOPY);
                        SelectObject(mdc, old);
                        DeleteDC(mdc);
                        BitBlt(dc, 0, g_anim.dir * g_anim.h - off, bb.w, bb.h, bb.dc, 0, 0, SRCCOPY);
                    } else {
                        // 层级切换：旧画面缩小/放大并淡出，新画面反向复原并淡入
                        FillRectC(dc, {0, 0, bb.w, bb.h}, theme::Bg);
                        const double k = 0.12;
                        double sOld = 1.0 - g_anim.dir * k * e;
                        double sNew = 1.0 - g_anim.dir * k * (1.0 - e);
                        {
                            HDC odc = CreateCompatibleDC(dc);
                            HGDIOBJ o = SelectObject(odc, g_anim.prev);
                            DrawScaledAlpha(dc, odc, g_anim.w, g_anim.h, sOld, 1.0 - t);
                            SelectObject(odc, o);
                            DeleteDC(odc);
                        }
                        DrawScaledAlpha(dc, bb.dc, bb.w, bb.h, sNew, t);
                    }
                } else {
                    BitBlt(dc, 0, 0, bb.w, bb.h, bb.dc, 0, 0, SRCCOPY);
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
            break;
        case WM_MOUSEWHEEL: {
            // 滚轮：向下 = 下一个（月/年/下一页），向上 = 上一个
            StepBy(GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? -1 : +1);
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
                // 标题可点击：日 → 月历，月 → 年历
                if (PtInRect(&g_prev, pt) || PtInRect(&g_next, pt) || PtInRect(&g_titleSm, pt))
                    hand = true;
                if (PtInRect(&g_titleBig, pt)) hand = true;
            } else if (PtInRect(&g_listUp, pt) || PtInRect(&g_listDown, pt)) {
                hand = true;
            }
            for (const auto& c : g_cells)
                if (c.index >= 0 && c.inRange && PtInRect(&c.rc, pt)) hand = true;
            SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_totalBtn, pt)) {
                GotoTotal();
                return 0;
            }
            if (PtInRect(&g_stepUp, pt)) { StepBy(-1); return 0; }
            if (PtInRect(&g_stepDown, pt)) { StepBy(+1); return 0; }
            if (g_view == View::Year) {
                if (PtInRect(&g_listUp, pt)) { StepBy(-1); return 0; }
                if (PtInRect(&g_listDown, pt)) { StepBy(+1); return 0; }
                for (const auto& c : g_cells) {
                    if (c.index >= 0 && c.inRange && PtInRect(&c.rc, pt)) {
                        g_year = c.index;
                        SwitchViewAnimated(View::Month);   // 缩小回月历
                        return 0;
                    }
                }
                return 0;
            }
            if (PtInRect(&g_prev, pt)) { StepBy(-1); return 0; }
            if (PtInRect(&g_next, pt)) { StepBy(+1); return 0; }
            // 点标题往上一层：日 → 月历 → 年历
            if (PtInRect(&g_titleSm, pt)) {
                SwitchViewAnimated(g_view == View::Day ? View::Month : View::Year);
                return 0;
            }
            if (g_view == View::Day && PtInRect(&g_titleBig, pt)) {
                SwitchViewAnimated(View::Month);
                return 0;
            }
            if (g_view == View::Month && PtInRect(&g_titleBig, pt)) {
                SwitchViewAnimated(View::Year);
                return 0;
            }
            for (const auto& c : g_cells) {
                if (c.index < 0 || !PtInRect(&c.rc, pt)) continue;
                if (g_view == View::Day) {
                    uint32_t key = MakeDayKey(g_year, g_month, c.index);
                    if (DayKeyDiff(key, store::TodayKey()) > 0) return 0;
                    CloseInternal();
                    ui::GoToDay(key);
                    return 0;
                }
                if (g_view == View::Month) {
                    g_month = c.index;
                    SwitchViewAnimated(View::Day);   // 放大回日历
                    return 0;
                }
            }
            return 0;
        }
        case WM_DESTROY:
            KillTimer(hwnd, 3);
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
    wc.style = CS_DROPSHADOW;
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
        g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, APP_CLASS_CAL, L"",
                                 WS_POPUP | WS_BORDER, 0, 0, 800, 600, owner, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
    }
    if (!g_hwnd) return;
    g_dpi = DpiOf(g_hwnd);
    g_s = g_dpi / 96.0;
    CreateFonts(g_fonts, g_dpi);
    ComputeSize();
    BuildContent();
    PositionWindow();
    ShowWindow(g_hwnd, SW_SHOW);
    {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(g_hwnd, 20, &dark, sizeof(dark));
        COLORREF bc = theme::Primary;
        DwmSetWindowAttribute(g_hwnd, 34, &bc, sizeof(bc));
    }
    SetForegroundWindow(g_hwnd);
    SetFocus(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void Close() { CloseInternal(); }

bool IsOpen() { return g_shown; }

} // namespace calendar
