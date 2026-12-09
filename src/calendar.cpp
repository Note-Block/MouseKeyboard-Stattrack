#include "calendar.h"

#include "app.h"
#include "config.h"
#include "store.h"
#include "theme.h"
#include "ui.h"
#include "util.h"

namespace calendar {
namespace {

enum class View { Day, Year, YearList };

struct CalCell {
    RECT         rc = {};
    int          index = -1; // 日=1..31 月=1..12 年=年份
    bool         inRange = false;
    bool         isToday = false;
    bool         hasData = false;
    bool         leftAlign = false;
    double       heat = 0.0;
    uint64_t     keys = 0;
    uint64_t     clicks = 0;
    double       dist = 0.0;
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

RECT g_prev = {}, g_next = {}, g_yearText = {}, g_monthText = {}, g_listUp = {}, g_listDown = {};
std::vector<CalCell> g_cells;
RECT g_weekRow[7] = {};
bool g_shown = false;

constexpr int YEARLIST_ROWS = 8;
constexpr int MIN_YEAR = 1990;

int CurrentYear() {
    int y, m, d;
    SplitDayKey(store::TodayKey(), y, m, d);
    return y;
}

// ---------------- 内容 ----------------
std::wstring CellLine1(uint64_t keys) { return L"键盘:" + FmtPlainU64(keys) + L"次"; }

std::wstring CellLine2(double dist, uint64_t clicks) {
    return L"鼠标:" + FmtPlainU64((uint64_t)llround(dist)) + L"m," + FmtPlainU64(clicks) + L"次";
}

// 键盘 60% + 鼠标移动 20% + 鼠标按键 20%，按当前视图的最大值归一
void FillHeat(std::vector<CalCell>& cells) {
    double maxK = 0, maxD = 0, maxC = 0;
    for (auto& c : cells) {
        if (!c.inRange) continue;
        maxK = std::max(maxK, (double)c.keys);
        maxD = std::max(maxD, c.dist);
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
        double nd = maxD > 0 ? c.dist / maxD : 0.0;
        double nc = maxC > 0 ? (double)c.clicks / maxC : 0.0;
        double score = 0.6 * nk + 0.2 * nd + 0.2 * nc;
        c.hasData = (c.keys + c.clicks) > 0 || c.dist > 0;
        if (!c.hasData) score = 0;
        c.heat = std::pow(std::clamp(score, 0.0, 1.0), 0.55);
        if (!c.hasData) {
            c.line1.clear();
            c.line2.clear();
        }
    }
}

int Pad() { return (int)lround(18 * g_s); }
int HeaderH() { return (int)lround(96 * g_s); }
int WeekH() { return (int)lround(26 * g_s); }

struct Metrics {
    int cols = 7, rows = 6;
    int cellW = 168, cellH = 82, gap = 6;
};

Metrics MetricsForView() {
    Metrics m;
    switch (g_view) {
        case View::Day:
            m.cols = 7;
            m.rows = 6;
            m.cellW = (int)lround(170 * g_s);
            m.cellH = (int)lround(82 * g_s);
            m.gap = (int)lround(6 * g_s);
            break;
        case View::Year:
            m.cols = 4;
            m.rows = 3;
            m.cellW = (int)lround(284 * g_s);
            m.cellH = (int)lround(112 * g_s);
            m.gap = (int)lround(10 * g_s);
            break;
        case View::YearList:
            m.cols = 1;
            m.rows = YEARLIST_ROWS;
            m.cellW = (int)lround(430 * g_s);
            m.cellH = (int)lround(58 * g_s);
            m.gap = (int)lround(5 * g_s);
            break;
    }
    return m;
}

void ComputeLayout() {
    Metrics m = MetricsForView();
    int pad = Pad();
    g_W = 2 * pad + m.cols * m.cellW + (m.cols - 1) * m.gap;
    int top = pad + HeaderH();
    if (g_view == View::Day) top += WeekH();
    int extra = (g_view == View::YearList) ? (int)lround(44 * g_s) : 0;
    g_H = top + extra + m.rows * m.cellH + (m.rows - 1) * m.gap + pad + extra;

    g_prev = {pad, pad + (int)lround(22 * g_s), pad + (int)lround(44 * g_s),
              pad + (int)lround(66 * g_s)};
    g_next = {g_W - pad - (int)lround(44 * g_s), pad + (int)lround(22 * g_s), g_W - pad,
              pad + (int)lround(66 * g_s)};
    g_yearText = {pad + (int)lround(56 * g_s), pad + (int)lround(12 * g_s),
                  pad + (int)lround(340 * g_s), pad + (int)lround(38 * g_s)};
    g_monthText = {pad + (int)lround(56 * g_s), pad + (int)lround(40 * g_s),
                   pad + (int)lround(340 * g_s), pad + (int)lround(82 * g_s)};

    for (int i = 0; i < 7; ++i) {
        int x = pad + i * (m.cellW + m.gap);
        g_weekRow[i] = {x, pad + HeaderH(), x + m.cellW, pad + HeaderH() + WeekH()};
    }

    int topCells = pad + HeaderH();
    if (g_view == View::Day) topCells += WeekH();
    g_listUp = {pad, topCells, g_W - pad, topCells + (int)lround(38 * g_s)};
    g_listDown = {pad, g_H - pad - (int)lround(38 * g_s), g_W - pad, g_H - pad};
    topCells += extra;

    g_cells.clear();
    for (int r = 0; r < m.rows; ++r) {
        for (int c = 0; c < m.cols; ++c) {
            CalCell cell;
            int x = pad + c * (m.cellW + m.gap);
            int y = topCells + r * (m.cellH + m.gap);
            cell.rc = {x, y, x + m.cellW, y + m.cellH};
            g_cells.push_back(cell);
        }
    }
}

void BuildDayCells() {
    int firstDow = WeekdayMon(g_year, g_month, 1);
    int dim = DaysInMonth(g_year, g_month);
    uint32_t today = store::TodayKey();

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
        c.dist = s.mouseM + s.penM;
        c.isToday = (key == today);
        c.big = std::to_wstring(dayNo);
        bool future = DayKeyDiff(key, today) > 0;
        c.line1 = future ? std::wstring() : CellLine1(c.keys);
        c.line2 = future ? std::wstring() : CellLine2(c.dist, c.clicks);
    }
    FillHeat(g_cells);
}

void BuildYearCells() {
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
        c.dist = s.mouseM + s.penM;
        wchar_t buf[16];
        swprintf_s(buf, L"%d月", mon);
        c.big = buf;
        c.line1 = CellLine1(c.keys);
        c.line2 = CellLine2(c.dist, c.clicks);
    }
    FillHeat(g_cells);
}

void BuildYearListCells() {
    for (int i = 0; i < (int)g_cells.size(); ++i) {
        CalCell& c = g_cells[i];
        int year = g_yearTop - i; // 由新到旧
        c.index = year;
        c.inRange = year >= MIN_YEAR;
        c.leftAlign = true;
        DaySummary s = store::SummaryRange(MakeDayKey(year, 1, 1), MakeDayKey(year, 12, 31));
        c.keys = s.keys;
        c.clicks = s.clicks;
        c.dist = s.mouseM + s.penM;
        c.big = std::to_wstring(year);
        c.line1 = CellLine1(c.keys);
        c.line2 = CellLine2(c.dist, c.clicks);
    }
    FillHeat(g_cells);
}

void BuildContent() {
    ComputeLayout();
    switch (g_view) {
        case View::Day: BuildDayCells(); break;
        case View::Year: BuildYearCells(); break;
        case View::YearList: BuildYearListCells(); break;
    }
}

void ResizeWindow() {
    SetWindowPos(g_hwnd, HWND_TOP, 0, 0, g_W, g_H, SWP_NOMOVE | SWP_NOACTIVATE);
    RECT orc = {}, work = {};
    GetWindowRect(g_owner ? g_owner : GetForegroundWindow(), &orc);
    HMONITOR mon = MonitorFromRect(&orc, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    work = mi.rcWork;
    int x = orc.left + ((orc.right - orc.left) - g_W) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - g_H) / 2;
    x = std::clamp<int>(x, (int)work.left + 8, std::max((int)work.left + 8, (int)work.right - g_W - 8));
    y = std::clamp<int>(y, (int)work.top + 8, std::max((int)work.top + 8, (int)work.bottom - g_H - 8));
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

void DrawCell(HDC dc, const CalCell& c) {
    if (!c.inRange && !c.big.empty()) {
        // 年列表中超出范围的年份
        return;
    }
    if (c.index < 0) {
        FrameRectC(dc, c.rc, theme::Mix(theme::Bg, theme::Border, 0.10), 1);
        return;
    }
    FillRectC(dc, c.rc, theme::Heat(c.heat));
    COLORREF border = c.isToday ? theme::Text : theme::Border;
    if (!c.hasData && !c.isToday) border = theme::Mix(theme::Bg, theme::Border, 0.45);
    FrameRectC(dc, c.rc, border, c.isToday ? 2 : 1);

    int h = c.rc.bottom - c.rc.top;
    COLORREF bigColor = c.hasData ? theme::Text : (c.isToday ? theme::Text : theme::TextFaint);

    if (c.leftAlign) {
        RECT bigRc = {c.rc.left + (int)lround(16 * g_s), c.rc.top + (int)lround(5 * g_s),
                      c.rc.right - (int)lround(10 * g_s), c.rc.top + (int)lround(5 * g_s) + (int)lround(24 * g_s)};
        DrawTextLeft(dc, c.big, bigRc, g_fonts.cell, bigColor);
        if (!c.line1.empty()) {
            RECT l1 = {bigRc.left + (int)lround(90 * g_s), c.rc.top + (int)lround(6 * g_s),
                       c.rc.right - (int)lround(10 * g_s), c.rc.top + (int)lround(6 * g_s) + (int)lround(20 * g_s)};
            RECT l2 = {l1.left, l1.bottom - (int)lround(1 * g_s), l1.right,
                       l1.bottom - (int)lround(1 * g_s) + (int)lround(20 * g_s)};
            DrawTextLeft(dc, c.line1, l1, g_fonts.cellSm, theme::TextDim);
            DrawTextLeft(dc, c.line2, l2, g_fonts.cellSm, theme::TextDim);
        }
        return;
    }

    RECT bigRc = {c.rc.left + 4, c.rc.top + (int)lround(h * 0.05), c.rc.right - 4,
                  c.rc.top + (int)lround(h * 0.05) + (int)lround(h * 0.34)};
    DrawTextC(dc, c.big, bigRc, g_fonts.cell, bigColor,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    if (!c.line1.empty()) {
        int lineH = (int)lround(h * 0.20);
        RECT l1 = {c.rc.left + (int)lround(7 * g_s), c.rc.bottom - 2 * lineH - (int)lround(3 * g_s),
                   c.rc.right - (int)lround(4 * g_s), c.rc.bottom - lineH - (int)lround(3 * g_s)};
        RECT l2 = {l1.left, c.rc.bottom - lineH - (int)lround(3 * g_s), l1.right,
                   c.rc.bottom - (int)lround(3 * g_s)};
        DrawTextLeft(dc, c.line1, l1, g_fonts.cellSm, theme::TextDim);
        DrawTextLeft(dc, c.line2, l2, g_fonts.cellSm, theme::TextDim);
    }
}

void PaintHeader(HDC dc) {
    int pad = Pad();
    if (g_view == View::YearList) {
        RECT t = {pad + (int)lround(4 * g_s), pad + (int)lround(10 * g_s), g_W - pad,
                  pad + (int)lround(34 * g_s)};
        DrawTextLeft(dc, L"点击年份查看该年各月统计", t, g_fonts.label, theme::TextDim);
    } else {
        std::wstring small = (g_view == View::Day) ? (std::to_wstring(g_year) + L"年")
                                                   : std::wstring(L"返回年份列表");
        DrawTextLeft(dc, small, g_yearText, g_fonts.label, theme::TextDim);
        std::wstring ms;
        if (g_view == View::Day) {
            ms = std::to_wstring(g_month) + L"月";
        } else {
            ms = std::to_wstring(g_year) + L"年";
        }
        DrawTextLeft(dc, ms, g_monthText, g_fonts.title, theme::Text);
        DrawArrow(dc, g_prev, true, theme::Text);
        DrawArrow(dc, g_next, false, theme::Text);
    }
    (void)pad;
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
    if (g_view == View::YearList) {
        PaintPaging(dc, g_listUp, true);
        PaintPaging(dc, g_listDown, false);
    }
    for (const auto& c : g_cells) DrawCell(dc, c);
}

// ---------------- 交互 ----------------
void CloseInternal() {
    g_shown = false;
    if (g_hwnd) ShowWindow(g_hwnd, SW_HIDE);
}

void ChangeMonth(int delta) {
    g_month += delta;
    while (g_month > 12) { g_month -= 12; g_year++; }
    while (g_month < 1) { g_month += 12; g_year--; }
    BuildContent();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void ChangeYear(int delta) {
    g_year = std::max(MIN_YEAR, g_year + delta);
    BuildContent();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void PageYearList(int delta) {
    int lo = MIN_YEAR + YEARLIST_ROWS - 1;
    int hi = CurrentYear();
    int next = g_yearTop + delta;
    next = std::clamp(next, lo, std::max(lo, hi));
    if (next == g_yearTop) return;
    g_yearTop = next;
    BuildContent();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void GotoYearList() {
    int cur = CurrentYear();
    g_view = View::YearList;
    g_yearTop = std::clamp(g_year + 3, MIN_YEAR + YEARLIST_ROWS - 1, std::max(MIN_YEAR + YEARLIST_ROWS - 1, cur));
    BuildContent();
    ResizeWindow();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void GotoYearView() {
    g_view = View::Year;
    BuildContent();
    ResizeWindow();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void GotoDayView() {
    g_view = View::Day;
    BuildContent();
    ResizeWindow();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            CreateFonts(g_fonts, DpiOf(hwnd));
            return 0;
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
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && g_shown) CloseInternal();
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                CloseInternal();
                return 0;
            }
            if (g_view == View::Day) {
                if (wParam == VK_LEFT) { ChangeMonth(-1); return 0; }
                if (wParam == VK_RIGHT) { ChangeMonth(1); return 0; }
                if (wParam == VK_UP) { GotoYearView(); return 0; }
            } else if (g_view == View::Year) {
                if (wParam == VK_LEFT) { ChangeYear(-1); return 0; }
                if (wParam == VK_RIGHT) { ChangeYear(1); return 0; }
                if (wParam == VK_DOWN) { GotoDayView(); return 0; }
            } else {
                if (wParam == VK_UP) { PageYearList(1); return 0; }
                if (wParam == VK_DOWN) { PageYearList(-1); return 0; }
                if (wParam == VK_RIGHT) { GotoYearView(); return 0; }
            }
            break;
        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            bool hand = false;
            if (g_view != View::YearList) {
                if (PtInRect(&g_prev, pt) || PtInRect(&g_next, pt) || PtInRect(&g_yearText, pt))
                    hand = true;
                if (g_view == View::Day && PtInRect(&g_monthText, pt)) hand = true;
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
            if (g_view == View::YearList) {
                if (PtInRect(&g_listUp, pt)) { PageYearList(1); return 0; }
                if (PtInRect(&g_listDown, pt)) { PageYearList(-1); return 0; }
                for (const auto& c : g_cells) {
                    if (c.index >= 0 && c.inRange && PtInRect(&c.rc, pt)) {
                        g_year = c.index;
                        GotoYearView();
                        return 0;
                    }
                }
                return 0;
            }
            if (PtInRect(&g_prev, pt)) {
                if (g_view == View::Day) ChangeMonth(-1); else ChangeYear(-1);
                return 0;
            }
            if (PtInRect(&g_next, pt)) {
                if (g_view == View::Day) ChangeMonth(1); else ChangeYear(1);
                return 0;
            }
            if (PtInRect(&g_yearText, pt)) {
                GotoYearList();
                return 0;
            }
            if (g_view == View::Day && PtInRect(&g_monthText, pt)) {
                GotoYearView();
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
                if (g_view == View::Year) {
                    g_month = c.index;
                    GotoDayView();
                    return 0;
                }
            }
            return 0;
        }
        case WM_DESTROY:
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
    BuildContent();
    ResizeWindow();
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    SetFocus(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void Close() { CloseInternal(); }

bool IsOpen() { return g_shown; }

} // namespace calendar
