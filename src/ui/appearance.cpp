#include "ui/appearance.h"

#include "app/app.h"
#include "core/config.h"
#include "ui/heatgrad.h"
#include "ui/theme.h"
#include "ui/appicon.h"
#include "ui/ui.h"
#include "core/util.h"

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

constexpr DWORD kWinStyle = WS_POPUP | WS_THICKFRAME;   // 带边框才有系统阴影

namespace appearance {
namespace {

constexpr int kRows = 5;

struct RowState {
    COLORREF color = 0;  // 当前颜色（真实值，避免 HSL 往返漂移）
    double   h = 0.0;    // 0..360
    double   s = 0.0;    // 0..100
    double   l = 0.0;    // 0..100
    RECT     swatch{};
    RECT     slider[3] = {};
    RECT     track[3] = {};
    RECT     num[3] = {};
    RECT     editRect{};      // 十六进制输入框的矩形（自绘边框用）
    HWND     edit = nullptr;
    HWND     numEdit[3] = {};
};

HWND   g_hwnd = nullptr;
HWND   g_owner = nullptr;
// 关闭模态窗口时把激活状态还给 owner：
// 只 EnableWindow(owner, TRUE) 不会激活它，销毁后焦点会掉到别的进程（比如资源管理器）
static void RestoreOwner() {
    if (!g_owner) return;
    EnableWindow(g_owner, TRUE);
    if (IsWindowVisible(g_owner)) SetForegroundWindow(g_owner);
}
Fonts  g_fonts;
int    g_dpi = 96;
double g_s = 1.0;
int    g_W = 680, g_H = 384;
RowState g_rows[kRows];
theme::Palette g_orig;
RECT   g_btnReset{}, g_btnCancel{}, g_btnDone{}, g_btnGrad{};
bool   g_updatingEdit = false;
const wchar_t* kNames[kRows] = {L"主题色", L"高光色", L"低光色", L"边框色", L"字体色"};

int S(int v) { return (int)lround(v * g_s); }

// ---------------------------------------------------------------- 颜色换算
void RgbToHsl(double r, double g, double b, double& h, double& s, double& l) {
    r /= 255.0; g /= 255.0; b /= 255.0;
    double mx = std::max({r, g, b}), mn = std::min({r, g, b});
    l = (mx + mn) / 2.0;
    if (mx - mn < 1e-9) {
        h = 0.0;
        s = 0.0;
        return;
    }
    double d = mx - mn;
    s = (l > 0.5) ? d / (2.0 - mx - mn) : d / (mx + mn);
    if (mx == r) h = 60.0 * std::fmod((g - b) / d, 6.0);
    else if (mx == g) h = 60.0 * ((b - r) / d + 2.0);
    else h = 60.0 * ((r - g) / d + 4.0);
    if (h < 0) h += 360.0;
    s *= 100.0;  // 统一用百分比
    l *= 100.0;
}

double Hue2Rgb(double p, double q, double t) {
    if (t < 0) t += 1.0;
    if (t > 1) t -= 1.0;
    if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
    if (t < 1.0 / 2.0) return q;
    if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
    return p;
}

COLORREF HslToRgb(double h, double s, double l) {
    h = std::fmod(h, 360.0);
    if (h < 0) h += 360.0;
    s /= 100.0;
    l /= 100.0;
    auto to255 = [](double v) { return (BYTE)std::clamp((int)lround(v * 255.0), 0, 255); };
    if (s <= 1e-9) {
        BYTE v = to255(l);
        return RGB(v, v, v);
    }
    double q = (l < 0.5) ? l * (1.0 + s) : l + s - l * s;
    double p = 2.0 * l - q;
    double hk = h / 360.0;
    return RGB(to255(Hue2Rgb(p, q, hk + 1.0 / 3.0)), to255(Hue2Rgb(p, q, hk)),
               to255(Hue2Rgb(p, q, hk - 1.0 / 3.0)));
}

COLORREF RowColor(int i) { return g_rows[i].color; }

void SetRowFromColor(int i, COLORREF c) {
    g_rows[i].color = c;
    RgbToHsl(GetRValue(c), GetGValue(c), GetBValue(c), g_rows[i].h, g_rows[i].s, g_rows[i].l);
}

void ApplyHsl(int i) {
    g_rows[i].color = HslToRgb(g_rows[i].h, g_rows[i].s, g_rows[i].l);
}

std::wstring HexOf(COLORREF c) {
    wchar_t buf[8];
    swprintf_s(buf, L"%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
    return buf;
}

int HexValue(wchar_t ch) {
    if (ch >= L'0' && ch <= L'9') return ch - L'0';
    if (ch >= L'a' && ch <= L'f') return ch - L'a' + 10;
    if (ch >= L'A' && ch <= L'F') return ch - L'A' + 10;
    return -1;
}

bool ParseHex(const std::wstring& text, COLORREF& out) {
    std::wstring s;
    for (wchar_t ch : text)
        if (ch != L' ' && ch != L'#' && ch != L'#') s.push_back(ch);
    if (s.size() != 6) return false;
    int v = 0;
    for (wchar_t ch : s) {
        int d = HexValue(ch);
        if (d < 0) return false;
        v = v * 16 + d;
    }
    out = RGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
    return true;
}

// ---------------------------------------------------------------- 状态同步
// 解析 "84" / "84%" / "84 %"
bool ParsePercentNum(const std::wstring& text, int maxV, int& out) {
    std::wstring s;
    for (wchar_t ch : text)
        if (ch != L' ' && ch != L'%') s.push_back(ch);
    if (s.empty()) return false;
    for (wchar_t ch : s)
        if (ch < L'0' || ch > L'9') return false;
    long v = wcstol(s.c_str(), nullptr, 10);
    out = (int)std::clamp<long>(v, 0, maxV);
    return true;
}

void PaletteToRows() {
    const theme::Palette& p = theme::CurrentPalette();
    SetRowFromColor(0, p.primary);
    SetRowFromColor(1, p.hot);
    SetRowFromColor(2, p.bg);
    SetRowFromColor(3, p.border);
    SetRowFromColor(4, p.text);
}

theme::Palette RowsToPalette() {
    theme::Palette p;
    p.primary = RowColor(0);
    p.hot     = RowColor(1);
    p.bg      = RowColor(2);
    p.border  = RowColor(3);
    p.text    = RowColor(4);
    return p;
}

void SyncEdits() {
    g_updatingEdit = true;
    for (int i = 0; i < kRows; ++i) {
        if (g_rows[i].edit) SetWindowTextW(g_rows[i].edit, HexOf(RowColor(i)).c_str());
        int vals[3] = {(int)lround(g_rows[i].h), (int)lround(g_rows[i].s), (int)lround(g_rows[i].l)};
        for (int c = 0; c < 3; ++c) {
            if (!g_rows[i].numEdit[c]) continue;
            wchar_t buf[16];
            if (c == 0) swprintf_s(buf, L"%d", vals[c]);
            else swprintf_s(buf, L"%d%%", vals[c]);
            SetWindowTextW(g_rows[i].numEdit[c], buf);
        }
    }
    g_updatingEdit = false;
}

void ApplyLive() {
    theme::SetPalette(RowsToPalette());
    ui::RefreshFrameTheme();   // 标题栏/边框颜色跟着实时变化
}

BOOL CALLBACK RepaintProc(HWND h, LPARAM) {
    InvalidateRect(h, nullptr, TRUE);
    return TRUE;
}

void RepaintAll() { EnumThreadWindows(GetCurrentThreadId(), RepaintProc, 0); }

void Layout() {
    int pad = S(22);
    g_W = S(680);
    int headH = S(66);
    int rowH = S(64);
    g_H = headH + kRows * rowH + S(62);
    for (int i = 0; i < kRows; ++i) {
        int y = headH + i * rowH;
        g_rows[i].swatch = {S(104), y + S(6), S(136), y + S(26)};
        int sx = S(232);
        int sw = g_W - S(128) - sx;
        for (int c = 0; c < 3; ++c) {
            int sy = y + S(6) + c * S(16);
            g_rows[i].track[c] = {sx, sy + S(4), sx + sw, sy + S(8)};
            g_rows[i].slider[c] = {sx - S(2), sy - S(2), sx + sw + S(8), sy + S(14)};
            g_rows[i].num[c] = {S(166), sy - S(1), S(166) + S(56), sy + S(13)};
        }
        int ex = g_W - S(112);
        RECT er = {ex, y + S(20), ex + S(88), y + S(42)};
        g_rows[i].editRect = er;
        if (g_rows[i].edit) {
            SetWindowPos(g_rows[i].edit, nullptr, er.left, er.top, er.right - er.left,
                         er.bottom - er.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    g_btnReset  = {pad, g_H - S(50), pad + S(110), g_H - S(18)};
    g_btnGrad   = {g_btnReset.right + S(10), g_btnReset.top, g_btnReset.right + S(10) + S(150), g_btnReset.bottom};
    g_btnDone   = {g_W - pad - S(96), g_H - S(50), g_W - pad, g_H - S(18)};
    g_btnCancel = {g_btnDone.left - S(12) - S(96), g_btnDone.top, g_btnDone.left - S(12),
                   g_btnDone.bottom};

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

void CreateEdits() {
    for (int i = 0; i < kRows; ++i) {
        int y = S(66) + i * S(64);
        int ex = g_W - S(112);
        g_rows[i].edit = CreateWindowExW(
            0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_UPPERCASE,
            ex, y + S(20), S(88), S(22), g_hwnd, (HMENU)(INT_PTR)(100 + i),
            GetModuleHandleW(nullptr), nullptr);
        for (int c = 0; c < 3; ++c) {
            g_rows[i].numEdit[c] = CreateWindowExW(
                0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_CENTER,
                g_rows[i].num[c].left, g_rows[i].num[c].top, S(56), S(14), g_hwnd,
                (HMENU)(INT_PTR)(400 + i * 3 + c), GetModuleHandleW(nullptr), nullptr);
            if (g_rows[i].numEdit[c]) {
                SendMessageW(g_rows[i].numEdit[c], WM_SETFONT, (WPARAM)g_fonts.tiny, TRUE);
                SendMessageW(g_rows[i].numEdit[c], EM_SETLIMITTEXT, 6, 0);
            }
        }
        if (g_rows[i].edit) {
            SendMessageW(g_rows[i].edit, WM_SETFONT, (WPARAM)g_fonts.body, TRUE);
            SendMessageW(g_rows[i].edit, EM_SETLIMITTEXT, 8, 0);
        }
    }
    SyncEdits();
}

void DrawSlider(HDC dc, const RECT& track, int kind, double h, double s, double l,
                double value, double maxValue) {
    int w = track.right - track.left;
    const int N = 48;
    for (int i = 0; i < N; ++i) {
        double t = i / (double)(N - 1);
        COLORREF c;
        if (kind == 0) c = HslToRgb(t * 360.0, std::max(s, 45.0), 50.0);        // 色相
        else if (kind == 1) c = HslToRgb(h, t * 100.0, std::clamp(l, 12.0, 88.0)); // 饱和度
        else c = HslToRgb(h, s, t * 100.0);                                        // 明度
        RECT seg = {track.left + (int)(w * i / (double)N), track.top,
                    track.left + (int)(w * (i + 1) / (double)N) + 1, track.bottom};
        FillRectC(dc, seg, c);
    }
    FrameRectC(dc, track, theme::Mix(theme::Border, theme::Bg, 0.45), 1);
    int cx = track.left + (int)(w * std::clamp(value / maxValue, 0.0, 1.0));
    RECT thumb = {cx - S(3), track.top - S(4), cx + S(3), track.bottom + S(4)};
    FillRectC(dc, thumb, theme::Text);
    FrameRectC(dc, thumb, theme::Bg, 1);
}

void PaintAll(HDC dc) {
    FillRectC(dc, {0, 0, g_W, g_H}, theme::Bg);
    FrameRectC(dc, {0, 0, g_W, g_H}, theme::Border, 1);

    RECT tr = {S(20), S(14), g_W - S(20), S(46)};
    DrawTextLeft(dc, L"自定义配色", tr, g_fonts.title, theme::Text);
    RECT sub = {S(20), S(44), g_W - S(20), S(64)};

    for (int i = 0; i < kRows; ++i) {
        int y = S(66) + i * S(64);
        RECT nr = {S(20), y + S(2), S(100), y + S(22)};
        DrawTextLeft(dc, kNames[i], nr, g_fonts.body, theme::Text);

        COLORREF c = RowColor(i);
        FillRectC(dc, g_rows[i].swatch, c);
        FrameRectC(dc, g_rows[i].swatch, theme::Mix(theme::Border, theme::Bg, 0.4), 1);

        const wchar_t* ch[3] = {L"H", L"S", L"L"};
        double vals[3] = {g_rows[i].h, g_rows[i].s, g_rows[i].l};
        double maxs[3] = {360.0, 100.0, 100.0};
        for (int k = 0; k < 3; ++k) {
            DrawSlider(dc, g_rows[i].track[k], k, g_rows[i].h, g_rows[i].s, g_rows[i].l, vals[k], maxs[k]);
            // 数值由输入框显示，这里只画通道字母（避免文字被输入框盖住一半）
            RECT lr = {S(148), g_rows[i].track[k].top - S(6), S(164),
                       g_rows[i].track[k].bottom + S(6)};
            DrawTextRight(dc, ch[k], lr, g_fonts.tiny, theme::TextDim);
        }
        RECT xr = {g_W - S(112), y + S(2), g_W - S(20), y + S(20)};
        DrawTextLeft(dc, L"十六进制", xr, g_fonts.tiny, theme::TextFaint);
    }

    // 输入框边框（边框色，自绘在控件外侧）
    for (int i = 0; i < kRows; ++i) {
        RECT r = g_rows[i].editRect;
        InflateRect(&r, 1, 1);
        FrameRectC(dc, r, theme::Border, 1);
        for (int c = 0; c < 3; ++c) {
            RECT n = g_rows[i].num[c];
            InflateRect(&n, 1, 1);
            FrameRectC(dc, n, theme::Border, 1);
        }
    }

    auto btn = [&](const RECT& rc, const wchar_t* text, bool primary) {
        FillRectC(dc, rc, primary ? theme::Hot : theme::Bg);   // 重要按钮用高光色，其余用主题色
        FrameRectC(dc, rc, primary ? theme::OnFill(theme::Hot) : theme::Border, 1);
        DrawTextC(dc, text, rc, g_fonts.body, primary ? theme::OnFill(theme::Hot) : theme::Text);
    };
    btn(g_btnReset, L"重置", false);
    btn(g_btnGrad, L"热力图色带", false);
    btn(g_btnCancel, L"取消", false);
    btn(g_btnDone, L"完成", true);
}

void SetChannelFromX(int row, int ch, int x) {
    RECT& t = g_rows[row].track[ch];
    int w = t.right - t.left;
    if (w <= 0) return;
    double ratio = std::clamp((x - t.left) / (double)w, 0.0, 1.0);
    if (ch == 0) g_rows[row].h = ratio * 360.0;
    else if (ch == 1) g_rows[row].s = ratio * 100.0;
    else g_rows[row].l = ratio * 100.0;
    ApplyHsl(row);
    ApplyLive();
    SyncEdits();
    RepaintAll();
}

int HitRow(POINT pt) {
    for (int i = 0; i < kRows; ++i)
        for (int c = 0; c < 3; ++c)
            if (PtInRect(&g_rows[i].slider[c], pt)) return i * 3 + c;
    return -1;
}

void Commit() {
    theme::Palette p = RowsToPalette();
    g_cfg.themePrimary = (GetRValue(p.primary) << 16) | (GetGValue(p.primary) << 8) | GetBValue(p.primary);
    g_cfg.themeHot = (GetRValue(p.hot) << 16) | (GetGValue(p.hot) << 8) | GetBValue(p.hot);
    g_cfg.themeBg = (GetRValue(p.bg) << 16) | (GetGValue(p.bg) << 8) | GetBValue(p.bg);
    g_cfg.themeBorder = (GetRValue(p.border) << 16) | (GetGValue(p.border) << 8) | GetBValue(p.border);
    g_cfg.themeText = (GetRValue(p.text) << 16) | (GetGValue(p.text) << 8) | GetBValue(p.text);
    SaveSettings();
    app::RefreshIcons();
}

void OnEditChanged(int row) {
    if (g_updatingEdit || row < 0 || row >= kRows) return;
    wchar_t buf[32] = {};
    GetWindowTextW(g_rows[row].edit, buf, 32);
    COLORREF c;
    if (!ParseHex(buf, c)) return;
    SetRowFromColor(row, c);
    ApplyLive();
    g_updatingEdit = true;
    int vals[3] = {(int)lround(g_rows[row].h), (int)lround(g_rows[row].s), (int)lround(g_rows[row].l)};
    for (int k = 0; k < 3; ++k) {
        wchar_t b2[16];
        if (k == 0) swprintf_s(b2, L"%d", vals[k]);
        else swprintf_s(b2, L"%d%%", vals[k]);
        SetWindowTextW(g_rows[row].numEdit[k], b2);
    }
    g_updatingEdit = false;
    RepaintAll();
}

void OnEditDone(int row) {
    if (row < 0 || row >= kRows) return;
    g_updatingEdit = true;
    SetWindowTextW(g_rows[row].edit, HexOf(RowColor(row)).c_str());
    g_updatingEdit = false;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_NCHITTEST:
            // 只取系统阴影与边框，不允许拖动边框改变大小
            return HTCLIENT;
        case WM_CREATE: {
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
            g_dpi = DpiOf(hwnd);
            g_s = g_dpi / 96.0;
            CreateFonts(g_fonts, g_dpi);
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (g_updatingEdit) return 0;
            if (id >= 100 && id < 100 + kRows) {
                int row = id - 100;
                if (code == EN_CHANGE) OnEditChanged(row);
                else if (code == EN_KILLFOCUS) OnEditDone(row);
            } else if (id >= 400 && id < 400 + kRows * 3 && code == EN_CHANGE) {
                int idx = id - 400;
                int row = idx / 3, ch = idx % 3;
                wchar_t buf[32] = {};
                GetWindowTextW((HWND)lParam, buf, 32);
                int v = 0;
                if (ParsePercentNum(buf, ch == 0 ? 360 : 100, v)) {
                    if (ch == 0) g_rows[row].h = v;
                    else if (ch == 1) g_rows[row].s = v;
                    else g_rows[row].l = v;
                    ApplyHsl(row);
                    ApplyLive();
                    g_updatingEdit = true;
                    SetWindowTextW(g_rows[row].edit, HexOf(RowColor(row)).c_str());
                    g_updatingEdit = false;
                    RepaintAll();
                }
            }
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            // 输入框：填充低光色、文字字体色（边框由 PaintAll 用边框色自绘）
            HDC dc = (HDC)wParam;
            static HBRUSH br = nullptr;
            static COLORREF brc = 0;
            if (!br || brc != theme::PanelBg) {
                if (br) DeleteObject(br);
                br = CreateSolidBrush(theme::PanelBg);
                brc = theme::PanelBg;
            }
            SetBkColor(dc, theme::PanelBg);
            SetTextColor(dc, theme::Text);
            return (LRESULT)br;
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
        case WM_LBUTTONDOWN: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            int hit = HitRow(pt);
            if (hit >= 0) {
                SetCapture(hwnd);
                SetChannelFromX(hit / 3, hit % 3, pt.x);
                SetFocus(hwnd);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (GetCapture() == hwnd) {
                POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                int hit = HitRow(pt);
                if (hit >= 0) SetChannelFromX(hit / 3, hit % 3, pt.x);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (GetCapture() == hwnd) {
                ReleaseCapture();
                return 0;
            }
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_btnGrad, pt)) {
                heatgrad::Open(hwnd);
                return 0;
            }
            if (PtInRect(&g_btnReset, pt)) {
                theme::SetPalette(theme::DefaultPalette());
                PaletteToRows();
                SyncEdits();
                RepaintAll();
                app::RefreshIcons();
                return 0;
            }
            if (PtInRect(&g_btnCancel, pt)) {
                theme::SetPalette(g_orig);
                RepaintAll();
                app::RefreshIcons();
                RestoreOwner();
                 DestroyWindow(hwnd);
                return 0;
            }
            if (PtInRect(&g_btnDone, pt)) {
                Commit();
                RepaintAll();
                RestoreOwner();
                 DestroyWindow(hwnd);
                return 0;
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                theme::SetPalette(g_orig);
                RepaintAll();
                app::RefreshIcons();
                RestoreOwner();
                 DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            theme::SetPalette(g_orig);
            RepaintAll();
            app::RefreshIcons();
            RestoreOwner();
             DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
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
    wc.lpszClassName = L"MKStat_Appearance";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    RegisterClassExW(&wc);
}

void Open(HWND owner) {
    if (g_hwnd) {
        SetForegroundWindow(g_hwnd);
        return;
    }
    g_owner = owner;
    g_orig = theme::CurrentPalette();
    PaletteToRows();
    g_hwnd = CreateWindowExW(0, L"MKStat_Appearance", L"外观",
                             kWinStyle, 0, 0, 680, 384, owner, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    if (!g_hwnd) return;
    appicon::ApplyToWindow(g_hwnd);
    Layout();
    CreateEdits();
    EnableWindow(owner, FALSE);
    ShowWindow(g_hwnd, SW_SHOW);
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

} // namespace appearance
