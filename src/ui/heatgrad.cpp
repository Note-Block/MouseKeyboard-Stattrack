#include "ui/heatgrad.h"

#include "app/app.h"
#include "ui/theme.h"
#include "ui/appicon.h"
#include "core/util.h"

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

constexpr DWORD kWinStyle = WS_POPUP | WS_THICKFRAME;   // 带边框才有系统阴影

namespace heatgrad {
namespace {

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
int    g_W = 780, g_H = 460;

theme::HeatGradient g_orig;
theme::HeatGradient g_model;

int  g_selIdx = 0;      // 选中的颜色色标
int  g_midIdx = 0;      // 选中的过渡中点
bool g_midSelected = false;

enum class Drag { None, Stop, Mid, Hsl };
Drag g_drag = Drag::None;
int  g_dragCh = 0;
int  g_hslCacheIdx = -1;      // 缓存的 HSL 属于哪个色标
double g_hslCache[3] = {0, 0, 0};

RECT g_band{}, g_stopRow{};
RECT g_btnAdd{}, g_btnDel{}, g_btnReset{}, g_btnCancel{}, g_btnDone{};
RECT g_swatch{}, g_hslTrack[3], g_hslEdit[3];
HWND g_hexEdit = nullptr;
HWND g_hslEditHwnd[3] = {};
bool g_updatingEdits = false;

int S(int v) { return (int)lround(v * g_s); }

// ---------------------------------------------------------------- 颜色工具
void RgbToHsl(double r, double g, double b, double& h, double& s, double& l) {
    r /= 255.0; g /= 255.0; b /= 255.0;
    double mx = std::max({r, g, b}), mn = std::min({r, g, b});
    l = (mx + mn) / 2.0;
    if (mx - mn < 1e-9) { h = 0; s = 0; l *= 100.0; return; }
    double d = mx - mn;
    s = (l > 0.5) ? d / (2.0 - mx - mn) : d / (mx + mn);
    if (mx == r) h = 60.0 * std::fmod((g - b) / d, 6.0);
    else if (mx == g) h = 60.0 * ((b - r) / d + 2.0);
    else h = 60.0 * ((r - g) / d + 4.0);
    if (h < 0) h += 360.0;
    s *= 100.0;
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
    s /= 100.0; l /= 100.0;
    auto to255 = [](double v) { return (BYTE)std::clamp((int)lround(v * 255.0), 0, 255); };
    if (s <= 1e-9) { BYTE v = to255(l); return RGB(v, v, v); }
    double q = (l < 0.5) ? l * (1.0 + s) : l + s - l * s;
    double p = 2.0 * l - q;
    double hk = h / 360.0;
    return RGB(to255(Hue2Rgb(p, q, hk + 1.0 / 3.0)), to255(Hue2Rgb(p, q, hk)),
               to255(Hue2Rgb(p, q, hk - 1.0 / 3.0)));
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
        if (ch != L' ' && ch != L'#' && ch != L'%') s.push_back(ch);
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

// 解析 "84" / "84%" / "84 %"
bool ParsePercent(const std::wstring& text, int maxV, int& out) {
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

std::wstring HexOf(COLORREF c) {
    wchar_t buf[8];
    swprintf_s(buf, L"%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
    return buf;
}

// ---------------------------------------------------------------- 模型
COLORREF SelColor() {
    if (g_model.colors.empty()) return theme::Hot;
    g_selIdx = std::clamp(g_selIdx, 0, (int)g_model.colors.size() - 1);
    return g_model.colors[g_selIdx].color;
}

void SortModel() {
    std::stable_sort(g_model.colors.begin(), g_model.colors.end(),
                     [](const theme::HeatStop& a, const theme::HeatStop& b) { return a.pos < b.pos; });
}

int FindIdx(double pos) {
    for (size_t i = 0; i < g_model.colors.size(); ++i)
        if (std::abs(g_model.colors[i].pos - pos) < 1e-9) return (int)i;
    return 0;
}

void ApplyLive() {
    SortModel();
    theme::SetHeatGradient(g_model);
}

BOOL CALLBACK RepaintProc(HWND h, LPARAM) {
    InvalidateRect(h, nullptr, TRUE);
    return TRUE;
}

void RepaintAll() { EnumThreadWindows(GetCurrentThreadId(), RepaintProc, 0); }

void SyncEdits() {
    g_updatingEdits = true;
    COLORREF c = SelColor();
    if (g_hexEdit) SetWindowTextW(g_hexEdit, HexOf(c).c_str());
    double h, s, l;
    RgbToHsl(GetRValue(c), GetGValue(c), GetBValue(c), h, s, l);
    int vals[3] = {(int)lround(h), (int)lround(s), (int)lround(l)};
    for (int k = 0; k < 3; ++k) {
        if (!g_hslEditHwnd[k]) continue;
        wchar_t buf[16];
        if (k == 0) swprintf_s(buf, L"%d", vals[k]);
        else swprintf_s(buf, L"%d%%", vals[k]);
        SetWindowTextW(g_hslEditHwnd[k], buf);
    }
    g_updatingEdits = false;
}

void Layout() {
    int pad = S(24);
    g_W = S(780);
    g_H = S(470);

    g_band    = {pad, S(96), g_W - pad, S(156)};
    g_stopRow = {pad, S(156), g_W - pad, S(182)};

    g_swatch = {pad, S(212), pad + S(44), S(212) + S(26)};
    for (int i = 0; i < 3; ++i) {
        int y = S(206) + i * S(22);
        g_hslTrack[i] = {S(262), y + S(6), g_W - pad, y + S(12)};
        g_hslEdit[i]  = {S(200), y, S(200) + S(56), y + S(18)};
        if (g_hslEditHwnd[i]) {
            SetWindowPos(g_hslEditHwnd[i], nullptr, g_hslEdit[i].left, g_hslEdit[i].top,
                         S(56), S(18), SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    if (g_hexEdit) {
        SetWindowPos(g_hexEdit, nullptr, S(78), S(212), S(104), S(26),
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }

    g_btnAdd    = {pad, g_H - S(52), pad + S(96), g_H - S(20)};
    g_btnDel    = {g_btnAdd.right + S(8), g_btnAdd.top, g_btnAdd.right + S(8) + S(76), g_btnAdd.bottom};
    g_btnReset  = {g_btnDel.right + S(8), g_btnAdd.top, g_btnDel.right + S(8) + S(76), g_btnAdd.bottom};
    g_btnDone   = {g_W - pad - S(96), g_btnAdd.top, g_W - pad, g_btnAdd.bottom};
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

int BandX(double pos) {
    int w = g_band.right - g_band.left;
    return g_band.left + (int)lround(std::clamp(pos, 0.0, 1.0) * w);
}

double PosOfX(int x) {
    int w = g_band.right - g_band.left;
    if (w <= 0) return 0.0;
    return std::clamp((x - g_band.left) / (double)w, 0.0, 1.0);
}

// 第 i 个色标与第 i+1 个之间的过渡中点位置
double MidPos(int i) {
    if (i < 0 || i + 1 >= (int)g_model.colors.size()) return 0.0;
    const auto& a = g_model.colors[i];
    const auto& b = g_model.colors[i + 1];
    return a.pos + (b.pos - a.pos) * std::clamp(a.mid, 0.05, 0.95);
}

RECT MidRect(int i) {
    int cx = BandX(MidPos(i));
    int cy = g_stopRow.top + S(2);
    return {cx - S(6), cy, cx + S(6), cy + S(12)};
}

void DrawSquare(HDC dc, int cx, int top, COLORREF fill, bool sel) {
    RECT r = {cx - S(7), top, cx + S(7), top + S(14)};
    FillRectC(dc, r, fill);
    FrameRectC(dc, r, sel ? theme::Text : theme::Border, std::max(1, S(1)));
}

void DrawDiamond(HDC dc, const RECT& r, bool sel) {
    POINT pts[4] = {{(r.left + r.right) / 2, r.top},
                    {r.right, (r.top + r.bottom) / 2},
                    {(r.left + r.right) / 2, r.bottom},
                    {r.left, (r.top + r.bottom) / 2}};
    HBRUSH br = CreateSolidBrush(sel ? theme::Text : theme::Mix(theme::Bg, theme::Text, 0.65));
    HPEN pen = CreatePen(PS_SOLID, std::max(1, S(1)), sel ? theme::Text : theme::Border);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    Polygon(dc, pts, 4);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);
}

void PaintAll(HDC dc) {
    FillRectC(dc, {0, 0, g_W, g_H}, theme::Bg);
    FrameRectC(dc, {0, 0, g_W, g_H}, theme::Border, 1);

    RECT tr = {S(20), S(12), g_W - S(20), S(44)};
    DrawTextLeft(dc, L"热力图色带", tr, g_fonts.title, theme::Text);
    RECT sub = {S(20), S(42), g_W - S(20), S(64)};
    DrawTextLeft(dc, L"左测最热，右测最冷 ｜ 点击色带加色标，拖动色标改位置，点击色标改颜色",
                 sub, g_fonts.label, theme::TextDim);

    int w = g_band.right - g_band.left;
    for (int x = 0; x < w; ++x) {
        double pos = w > 1 ? x / (double)(w - 1) : 0.0;
        RECT seg = {g_band.left + x, g_band.top, g_band.left + x + 1, g_band.bottom};
        FillRectC(dc, seg, theme::HeatAt(pos));
    }
    FrameRectC(dc, g_band, theme::Border, 1);

    // 过渡中点（菱形）
    for (int i = 0; i + 1 < (int)g_model.colors.size(); ++i) {
        bool sel = g_midSelected && i == g_midIdx;
        DrawDiamond(dc, MidRect(i), sel);
    }
    // 颜色色标（方块）
    for (size_t i = 0; i < g_model.colors.size(); ++i) {
        bool sel = (!g_midSelected && (int)i == g_selIdx);
        DrawSquare(dc, BandX(g_model.colors[i].pos), g_stopRow.top + S(6),
                   g_model.colors[i].color, sel);
    }

    // 选中信息
    wchar_t info[64];
    if (g_midSelected) {
        double m = g_model.colors[std::clamp(g_midIdx, 0, (int)g_model.colors.size() - 1)].mid;
        swprintf_s(info, L"过渡中点 %d%% / %d%%", (int)lround(m * 100), (int)lround((1 - m) * 100));
        RECT ir = {S(20), S(190), S(400), S(206)};
        DrawTextLeft(dc, L"过渡中点", ir, g_fonts.body, theme::Text);
        RECT ir2 = {g_W - S(260), S(190), g_W - S(24), S(206)};
        DrawTextRight(dc, info, ir2, g_fonts.tiny, theme::TextDim);
    } else {
        double pos = g_model.colors[std::clamp(g_selIdx, 0, (int)g_model.colors.size() - 1)].pos;
        swprintf_s(info, L"位置 %d%%", (int)lround(pos * 100));
        RECT ir = {S(20), S(190), S(400), S(206)};
        DrawTextLeft(dc, L"色标颜色", ir, g_fonts.body, theme::Text);
        RECT ir2 = {g_W - S(260), S(190), g_W - S(24), S(206)};
        DrawTextRight(dc, info, ir2, g_fonts.tiny, theme::TextDim);
    }

    // 颜色编辑区
    COLORREF c = SelColor();
    FillRectC(dc, g_swatch, c);
    FrameRectC(dc, g_swatch, theme::Mix(theme::Border, theme::Bg, 0.4), 1);

    double h, s, l;
    RgbToHsl(GetRValue(c), GetGValue(c), GetBValue(c), h, s, l);
    double vals[3] = {h, s, l}, maxs[3] = {360.0, 100.0, 100.0};
    const wchar_t* names[3] = {L"H", L"S", L"L"};
    for (int k = 0; k < 3; ++k) {
        RECT lr = {S(186), g_hslTrack[k].top - S(5), S(198), g_hslTrack[k].bottom + S(5)};
        DrawTextRight(dc, names[k], lr, g_fonts.tiny, theme::TextDim);
        const RECT& t = g_hslTrack[k];
        int tw = t.right - t.left;
        for (int i = 0; i < 40; ++i) {
            double tt = i / 39.0;
            COLORREF cc;
            if (k == 0) cc = HslToRgb(tt * 360.0, std::max(s, 45.0), 50.0);
            else if (k == 1) cc = HslToRgb(h, tt * 100.0, std::clamp(l, 12.0, 88.0));
            else cc = HslToRgb(h, s, tt * 100.0);
            RECT seg = {t.left + (int)(tw * i / 40.0), t.top,
                        t.left + (int)(tw * (i + 1) / 40.0) + 1, t.bottom};
            FillRectC(dc, seg, cc);
        }
        FrameRectC(dc, t, theme::Mix(theme::Border, theme::Bg, 0.45), 1);
        int cx = t.left + (int)(tw * std::clamp(vals[k] / maxs[k], 0.0, 1.0));
        RECT th = {cx - S(3), t.top - S(3), cx + S(3), t.bottom + S(3)};
        FillRectC(dc, th, theme::Text);
    }

    auto btn = [&](const RECT& rc, const wchar_t* text, bool primary, bool enabled = true) {
        FillRectC(dc, rc, primary ? theme::Hot : theme::Bg);   // 重要按钮用高光色
        FrameRectC(dc, rc, enabled ? (primary ? theme::OnFill(theme::Hot) : theme::Border)
                                   : theme::Mix(theme::Border, theme::Bg, 0.6), 1);
        DrawTextC(dc, text, rc, g_fonts.body,
                  enabled ? (primary ? theme::OnFill(theme::Hot) : theme::Text)
                          : theme::Mix(theme::Text, theme::Bg, 0.55));
    };
    bool canDel = g_model.colors.size() > 2 &&
                  ((!g_midSelected && g_selIdx > 0 && g_selIdx < (int)g_model.colors.size() - 1) ||
                   g_midSelected);
    btn(g_btnAdd, L"＋色标", false);
    btn(g_btnDel, L"删除", false, canDel);
    btn(g_btnReset, L"重置", false);
    btn(g_btnCancel, L"取消", false);
    btn(g_btnDone, L"完成", true);
}

// ---------------------------------------------------------------- 交互

// 色标方块的命中区域外扩 4px，
RECT StopHit(int i) {
    int cx = BandX(g_model.colors[i].pos);
    int top = g_stopRow.top + S(6);
    RECT r = {cx - S(7) - S(4), top - S(4), cx + S(7) + S(4), top + S(14) + S(4)};
    return r;
}

void SelectNearest(int x) {
    int best = -1, bestD = 10000;
    for (size_t i = 0; i < g_model.colors.size(); ++i) {
        int d = std::abs(BandX(g_model.colors[i].pos) - x);
        if (d < bestD) { bestD = d; best = (int)i; }
    }
    g_midSelected = false;
    if (bestD <= S(10) && best >= 0) {
        g_selIdx = best;
        g_hslCacheIdx = -1;
        SyncEdits();   // HSL 十六进制立刻更新
        return;
    }
    // 新色标：取当前位置色带上的颜色
    double pos = PosOfX(x);
    COLORREF c = theme::HeatAt(pos);
    g_model.colors.push_back({pos, c, 0.5});
    SortModel();
    g_selIdx = FindIdx(pos);
    ApplyLive();
    SyncEdits();
}

void MoveSelected(int x) {
    int i = g_selIdx;
    if (i <= 0 || i >= (int)g_model.colors.size() - 1) return; // 两端固定
    double lo = g_model.colors[i - 1].pos + 0.002;
    double hi = g_model.colors[i + 1].pos - 0.002;
    g_model.colors[i].pos = std::clamp(PosOfX(x), lo, hi);
    ApplyLive();
}

void MoveMid(int x) {
    int i = g_midIdx;
    if (i < 0 || i + 1 >= (int)g_model.colors.size()) return;
    const auto& a = g_model.colors[i];
    const auto& b = g_model.colors[i + 1];
    double span = b.pos - a.pos;
    if (span <= 1e-9) return;
    g_model.colors[i].mid = std::clamp((PosOfX(x) - a.pos) / span, 0.05, 0.95);
    ApplyLive();
}

// 选中变化时重新从颜色推导 HSL；拖动过程中以缓存为准，避免反复往返导致色值漂移
void EnsureHslCache() {
    if (g_hslCacheIdx == g_selIdx) return;
    COLORREF c = SelColor();
    RgbToHsl(GetRValue(c), GetGValue(c), GetBValue(c), g_hslCache[0], g_hslCache[1],
             g_hslCache[2]);
    g_hslCacheIdx = g_selIdx;
}

void SetHslChannel(int k, int x) {
    const RECT& t = g_hslTrack[k];
    int tw = t.right - t.left;
    if (tw <= 0) return;
    EnsureHslCache();
    double r = std::clamp((x - t.left) / (double)tw, 0.0, 1.0);
    if (k == 0) g_hslCache[0] = r * 360.0;
    else if (k == 1) g_hslCache[1] = r * 100.0;
    else g_hslCache[2] = r * 100.0;
    g_model.colors[g_selIdx].color = HslToRgb(g_hslCache[0], g_hslCache[1], g_hslCache[2]);
    ApplyLive();
    SyncEdits();
}

void Commit() {
    ApplyLive();
    theme::SaveHeatGradient();
    app::RefreshIcons();   // 图标每格取自色带，渐变变要重建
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
            if (g_updatingEdits) return 0;
            if (id == 300 && code == EN_CHANGE) {
                wchar_t buf[32] = {};
                GetWindowTextW(g_hexEdit, buf, 32);
                COLORREF c;
                if (ParseHex(buf, c)) {
                    g_model.colors[g_selIdx].color = c;
                    g_hslCacheIdx = -1;
                    ApplyLive();
                    g_updatingEdits = true;
                    double h, s, l;
                    RgbToHsl(GetRValue(c), GetGValue(c), GetBValue(c), h, s, l);
                    int vals[3] = {(int)lround(h), (int)lround(s), (int)lround(l)};
                    for (int k = 0; k < 3; ++k) {
                        wchar_t b2[16];
                        if (k == 0) swprintf_s(b2, L"%d", vals[k]);
                        else swprintf_s(b2, L"%d%%", vals[k]);
                        SetWindowTextW(g_hslEditHwnd[k], b2);
                    }
                    g_updatingEdits = false;
                    RepaintAll();
                }
            } else if (id >= 310 && id < 313 && code == EN_CHANGE) {
                int k = id - 310;
                int v = 0;
                wchar_t buf[32] = {};
                GetWindowTextW((HWND)lParam, buf, 32);
                if (ParsePercent(buf, k == 0 ? 360 : 100, v)) {
                    EnsureHslCache();
                    if (k == 0) g_hslCache[0] = v;
                    else if (k == 1) g_hslCache[1] = v;
                    else g_hslCache[2] = v;
                    g_model.colors[g_selIdx].color =
                        HslToRgb(g_hslCache[0], g_hslCache[1], g_hslCache[2]);
                    ApplyLive();
                    g_updatingEdits = true;
                    SetWindowTextW(g_hexEdit, HexOf(SelColor()).c_str());
                    g_updatingEdits = false;
                    RepaintAll();
                }
            }
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wParam;
            static HBRUSH br = nullptr;
            if (!br) br = CreateSolidBrush(theme::Mix(theme::Bg, theme::Border, 0.12));
            SetBkColor(dc, theme::Mix(theme::Bg, theme::Border, 0.12));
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
            for (int k = 0; k < 3; ++k) {
                if (PtInRect(&g_hslTrack[k], pt)) {
                    g_drag = Drag::Hsl;
                    g_dragCh = k;
                    SetCapture(hwnd);
                    SetHslChannel(k, pt.x);
                    return 0;
                }
            }
            for (int i = 0; i + 1 < (int)g_model.colors.size(); ++i) {
                RECT r = MidRect(i);
                if (PtInRect(&r, pt)) {
                    g_midSelected = true;
                    g_midIdx = i;
                    g_drag = Drag::Mid;
                    SetCapture(hwnd);
                    RepaintAll();
                    return 0;
                }
            }
            // 先看是否点中了某个色标方块
            for (int i = 0; i < (int)g_model.colors.size(); ++i) {
                RECT r = StopHit(i);
                if (PtInRect(&r, pt)) {
                    g_selIdx = i;
                    g_midSelected = false;
                    g_hslCacheIdx = -1;
                    SyncEdits();
                    g_drag = Drag::Stop;
                    SetCapture(hwnd);
                    RepaintAll();
                    return 0;
                }
            }
            // 再按 x 就近选择 / 在色带空白处新建
            RECT row = g_stopRow;
            row.left -= S(12);
            row.right += S(12);
            if (PtInRect(&row, pt) || PtInRect(&g_band, pt)) {
                SelectNearest(pt.x);
                g_drag = Drag::Stop;
                SetCapture(hwnd);
                RepaintAll();
                return 0;
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (g_drag == Drag::None) return 0;
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (g_drag == Drag::Hsl) SetHslChannel(g_dragCh, pt.x);
            else if (g_drag == Drag::Mid) MoveMid(pt.x);
            else MoveSelected(pt.x);
            RepaintAll();
            return 0;
        }
        case WM_LBUTTONUP: {
            if (g_drag != Drag::None) {
                g_drag = Drag::None;
                ReleaseCapture();
                return 0;
            }
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_btnAdd, pt)) {
                double pos = 0.5;
                COLORREF c = theme::HeatAt(pos);
                g_model.colors.push_back({pos, c, 0.5});
                SortModel();
                g_selIdx = FindIdx(pos);
                g_midSelected = false;
                ApplyLive();
                SyncEdits();
                RepaintAll();
                return 0;
            }
            if (PtInRect(&g_btnDel, pt)) {
                if (g_midSelected) {
                    g_model.colors[g_midIdx].mid = 0.5;
                } else if (g_model.colors.size() > 2 && g_selIdx > 0 &&
                           g_selIdx < (int)g_model.colors.size() - 1) {
                    g_model.colors.erase(g_model.colors.begin() + g_selIdx);
                    g_selIdx = std::clamp(g_selIdx, 0, (int)g_model.colors.size() - 1);
                }
                ApplyLive();
                SyncEdits();
                RepaintAll();
                return 0;
            }
            if (PtInRect(&g_btnReset, pt)) {
                g_model = theme::DefaultHeatGradient();
                g_selIdx = 0;
                g_midSelected = false;
                ApplyLive();
                SyncEdits();
                RepaintAll();
                return 0;
            }
            if (PtInRect(&g_btnCancel, pt)) {
                theme::SetHeatGradient(g_orig);
                RepaintAll();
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
                theme::SetHeatGradient(g_orig);
                RepaintAll();
                RestoreOwner();
                 DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            theme::SetHeatGradient(g_orig);
            RepaintAll();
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
    wc.lpszClassName = L"MKStat_HeatGrad";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
}

void Open(HWND owner) {
    if (g_hwnd) {
        SetForegroundWindow(g_hwnd);
        return;
    }
    g_owner = owner;
    g_orig = theme::CurrentHeatGradient();
    g_model = g_orig;
    g_selIdx = 0;
    g_midSelected = false;
    g_drag = Drag::None;
    g_hwnd = CreateWindowExW(0, L"MKStat_HeatGrad", L"热力图色带",
                             kWinStyle, 0, 0, 780, 470, owner, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    if (!g_hwnd) return;
    appicon::ApplyToWindow(g_hwnd);
    Layout();
    g_hexEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_UPPERCASE,
                                S(78), S(212), S(104), S(26), g_hwnd, (HMENU)300,
                                GetModuleHandleW(nullptr), nullptr);
    if (g_hexEdit) {
        SendMessageW(g_hexEdit, WM_SETFONT, (WPARAM)g_fonts.body, TRUE);
        SendMessageW(g_hexEdit, EM_SETLIMITTEXT, 8, 0);
    }
    for (int k = 0; k < 3; ++k) {
        g_hslEditHwnd[k] = CreateWindowExW(0, L"EDIT", L"",
                                           WS_CHILD | WS_VISIBLE | WS_BORDER | ES_CENTER,
                                           g_hslEdit[k].left, g_hslEdit[k].top, S(56), S(18),
                                           g_hwnd, (HMENU)(INT_PTR)(310 + k),
                                           GetModuleHandleW(nullptr), nullptr);
        if (g_hslEditHwnd[k]) {
            SendMessageW(g_hslEditHwnd[k], WM_SETFONT, (WPARAM)g_fonts.tiny, TRUE);
            SendMessageW(g_hslEditHwnd[k], EM_SETLIMITTEXT, 6, 0);
        }
    }
    SyncEdits();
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

} // namespace heatgrad
