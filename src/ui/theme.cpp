#include "ui/theme.h"
#include <deque>

#include "core/util.h"

static HFONT MakeFont(int dpi, int pt, bool bold, const wchar_t* face) {
    return CreateFontW(-MulDiv(pt, dpi, 72), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, face);
}

void CreateFonts(Fonts& f, int dpi) {
    DestroyFonts(f);
    if (dpi < 48) dpi = 48;   // 窗口缩小时字体也要能变小
    const wchar_t* ui = L"Microsoft YaHei UI";
    f.title = MakeFont(dpi, 24, true, ui);
    f.big = MakeFont(dpi, 20, true, ui);
    f.stat = MakeFont(dpi, 14, false, ui);
    f.label = MakeFont(dpi, 9, false, ui);
    f.body = MakeFont(dpi, 10, false, ui);
    f.key = MakeFont(dpi, 9, false, ui);
    f.keySm = MakeFont(dpi, 7, false, ui);
    f.keyCount = MakeFont(dpi, 8, false, ui);
    f.cell = MakeFont(dpi, 11, true, ui);
    f.cellBig = MakeFont(dpi, 20, true, ui);
    f.cellSm = MakeFont(dpi, 8, false, ui);
    f.cellXs = MakeFont(dpi, 7, false, ui);
    f.tiny = MakeFont(dpi, 9, false, ui);
}

void DestroyFonts(Fonts& f) {
    HFONT* all[] = {&f.title, &f.big, &f.stat, &f.label, &f.body, &f.key,
                    &f.keySm, &f.keyCount, &f.cell, &f.cellBig, &f.cellSm, &f.cellXs, &f.tiny};
    for (HFONT* p : all) {
        if (*p) {
            DeleteObject(*p);
            *p = nullptr;
        }
    }
}

namespace theme {

COLORREF Bg        = RGB(0x1a, 0x1b, 0x26);
COLORREF Primary   = RGB(0x1a, 0x1b, 0x26);
COLORREF Border    = RGB(0x6f, 0x78, 0x99);
COLORREF Hot       = RGB(0x6d, 0x8f, 0xf2);
COLORREF PanelBg   = RGB(0x13, 0x14, 0x1c);
COLORREF Text      = RGB(0xcd, 0xd2, 0xe6);
COLORREF TextDim   = RGB(0x6f, 0x78, 0x99);
COLORREF TextFaint = RGB(0x6d, 0x8f, 0xf2);
COLORREF KeyBorder = RGB(0x6f, 0x78, 0x99);
COLORREF Hover     = RGB(0x3c, 0x42, 0x50);

namespace {
Palette      g_pal;
HeatGradient g_grad;
bool         g_gradLoaded = false;
bool         g_gradCustomized = false; // 用户是否手动改过渐变
}

Palette DefaultPalette() { return Palette{}; }

const Palette& CurrentPalette() { return g_pal; }

void SetPalette(const Palette& p) {
    g_pal = p;
    Primary = p.primary;
    Hot     = p.hot;
    Bg      = p.bg;
    Border  = p.border;

    // 不再派生任何颜色：5 个颜色全部由用户控制
    //   Bg      = 主题色（窗口背景）
    //   PanelBg = 低光色（面板背景）
    //   Text    = 字体色；TextDim 用边框色（面板标签小字）；TextFaint 用高光色（单位/计数）
    Bg        = p.primary;
    Primary   = p.primary;
    PanelBg   = p.bg;
    Border    = p.border;
    Hot       = p.hot;
    Text      = p.text;
    TextDim   = p.border;
    TextFaint = p.hot;
    KeyBorder = p.border;
    Hover     = p.border;

    // 没手动改过热力图渐变时，让它跟着配色走（高光色 → 低光色）
    if (!g_gradCustomized) {
        g_grad = DefaultHeatGradient();
        g_gradLoaded = true;
    }
}

COLORREF Mix(COLORREF a, COLORREF b, double t) {
    if (t <= 0) return a;
    if (t >= 1) return b;
    auto ch = [t](int x, int y) {
        int v = (int)lround(x + (y - x) * t);
        return (BYTE)std::clamp(v, 0, 255);
    };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)),
               ch(GetBValue(a), GetBValue(b)));
}

namespace {

void SortGradient(HeatGradient& g) {
    std::stable_sort(g.colors.begin(), g.colors.end(),
                     [](const HeatStop& a, const HeatStop& b) { return a.pos < b.pos; });
}

// 位置 -> 颜色：相邻色标之间按 mid（过渡中点）做两段线性插值，等价 PS 的菱形滑块
COLORREF ColorAt(const HeatGradient& g, double pos) {
    if (g.colors.empty()) return Hot;
    if (pos <= g.colors.front().pos) return g.colors.front().color;
    if (pos >= g.colors.back().pos) return g.colors.back().color;
    for (size_t i = 1; i < g.colors.size(); ++i) {
        const HeatStop& b = g.colors[i];
        if (pos <= b.pos) {
            const HeatStop& a = g.colors[i - 1];
            double span = b.pos - a.pos;
            double t = span > 1e-9 ? (pos - a.pos) / span : 0.0;
            double m = std::clamp(a.mid, 0.05, 0.95);
            double t2 = (t <= m) ? 0.5 * t / m : 0.5 + 0.5 * (t - m) / (1.0 - m);
            return Mix(a.color, b.color, std::clamp(t2, 0.0, 1.0));
        }
    }
    return g.colors.back().color;
}
} // namespace

HeatGradient DefaultHeatGradient() {
    HeatGradient g;
    // 与旧版 Heat() 完全一致的三段：低光色 → 主题色 → 高光色
    g.colors.push_back({0.0, Hot, 0.5});                        // 最热
    g.colors.push_back({0.5, Mix(Hot, Bg, 0.62), 0.5});          // 中段
    g.colors.push_back({1.0, PanelBg, 0.5});                     // 最冷（未按下的键帽 = 低光色）
    return g;
}

void SetHeatGradient(const HeatGradient& g) {
    g_grad = g;
    SortGradient(g_grad);
    g_gradLoaded = true;
}

HeatGradient CurrentHeatGradient() {
    HeatGradient g = g_gradLoaded ? g_grad : DefaultHeatGradient();
    SortGradient(g);
    return g;
}

COLORREF HeatAt(double pos) {
    pos = std::clamp(pos, 0.0, 1.0);
    if (!g_gradLoaded) return Mix(Bg, Hot, 1.0 - pos);
    return ColorAt(g_grad, pos);
}

COLORREF Heat(double t) {
    if (!std::isfinite(t)) return Bg;
    // 渐变左端最热：t=1 → pos 0
    return HeatAt(1.0 - std::clamp(t, 0.0, 1.0));
}

void LoadHeatGradient() {
    g_grad = DefaultHeatGradient();
    g_gradLoaded = true;
    std::wstring colors = IniGetStr(GetSettingsPath(), L"heat", L"colors", L"");
    if (colors.empty()) return;
    std::vector<HeatStop> list;
    size_t start = 0;
    while (start <= colors.size()) {
        size_t end = colors.find(L';', start);
        if (end == std::wstring::npos) end = colors.size();
        std::wstring item = colors.substr(start, end - start);
        int pos = 0, rgb = 0, mid = 500;
        int got = swscanf_s(item.c_str(), L"%d:%x:%d", &pos, &rgb, &mid);
        if (got >= 2) {
            double p = std::clamp(pos / 1000.0, 0.0, 1.0);
            list.push_back({p, RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF),
                            (got >= 3) ? std::clamp(mid / 1000.0, 0.05, 0.95) : 0.5});
        }
        if (end == colors.size()) break;
        start = end + 1;
    }
    if (list.size() >= 2) {
        g_grad.colors = list;
        g_gradCustomized = true;
    }
    SortGradient(g_grad);
}

void SaveHeatGradient() {
    HeatGradient g = CurrentHeatGradient();
    std::wstring colors;
    for (size_t i = 0; i < g.colors.size(); ++i) {
        wchar_t buf[48];
        swprintf_s(buf, L"%d:%02X%02X%02X:%d", (int)lround(g.colors[i].pos * 1000.0),
                   GetRValue(g.colors[i].color), GetGValue(g.colors[i].color),
                   GetBValue(g.colors[i].color), (int)lround(g.colors[i].mid * 1000.0));
        if (i) colors += L';';
        colors += buf;
    }
    g_gradCustomized = true;
    IniSetStr(GetSettingsPath(), L"heat", L"colors", colors);
}
int Luma(COLORREF c) {
    return (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000;
}

// 按填充亮度选文字色：暗底浅字、中亮底近白字、亮底深字，保证任何热度都可读
COLORREF OnFill(COLORREF fill) {
    int l = Luma(fill);
    if (l > 132) return RGB(0x10, 0x12, 0x1c);
    if (l > 62) return RGB(0xf2, 0xf5, 0xff);
    return Text;
}

// 键帽文字用字体色；如果和键帽填充色太接近（对比不足），翻转一次亮度保证可读
COLORREF OnKeycap(COLORREF fill) {
    int lf = Luma(fill);
    int lt = Luma(Text);
    if (std::abs(lf - lt) >= 64) return Text;
    return (lf < 128) ? RGB(0xf2, 0xf5, 0xff) : RGB(0x10, 0x12, 0x1a);
}

COLORREF OnFillDim(COLORREF fill) {
    int l = Luma(fill);
    if (l > 132) return RGB(0x1e, 0x22, 0x33);
    if (l > 62) return RGB(0xc9, 0xd4, 0xf2);
    return TextDim;
}

} // namespace theme

void FillRectC(HDC dc, const RECT& r, COLORREF c) {
    HBRUSH br = CreateSolidBrush(c);
    FillRect(dc, &r, br);
    DeleteObject(br);
}

void FrameRectC(HDC dc, const RECT& r, COLORREF c, int w) {
    HBRUSH br = CreateSolidBrush(c);
    RECT t;
    t = {r.left, r.top, r.right, r.top + w};
    FillRect(dc, &t, br);
    t = {r.left, r.bottom - w, r.right, r.bottom};
    FillRect(dc, &t, br);
    t = {r.left, r.top, r.left + w, r.bottom};
    FillRect(dc, &t, br);
    t = {r.right - w, r.top, r.right, r.bottom};
    FillRect(dc, &t, br);
    DeleteObject(br);
}

void HLineC(HDC dc, int x1, int x2, int y, COLORREF c) {
    RECT r = {x1, y, x2, y + 1};
    FillRectC(dc, r, c);
}

void VLineC(HDC dc, int y1, int y2, int x, COLORREF c) {
    RECT r = {x, y1, x + 1, y2};
    FillRectC(dc, r, c);
}

void DrawTextC(HDC dc, const std::wstring& s, const RECT& r, HFONT font, COLORREF c, UINT flags) {
    if (s.empty() || !font) return;
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    RECT t = r;
    DrawTextW(dc, s.c_str(), (int)s.size(), &t, flags);
    SelectObject(dc, old);
}

void DrawTextRight(HDC dc, const std::wstring& s, const RECT& r, HFONT font, COLORREF c, UINT extra) {
    DrawTextC(dc, s, r, font, c, DT_RIGHT | extra);
}

void DrawTextLeft(HDC dc, const std::wstring& s, const RECT& r, HFONT font, COLORREF c, UINT extra) {
    DrawTextC(dc, s, r, font, c, DT_LEFT | extra);
}

// 后台缓冲缓存：每帧重建几 MB 位图太贵，按尺寸复用（最多 4 个）
struct BbSlot {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    int w = 0, h = 0;
};
std::deque<BbSlot> g_bbSlots;

bool BackBuffer::Begin(HWND hw) {
    End();
    RECT rc;
    GetClientRect(hw, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return false;
    hwnd = hw;
    for (size_t i = 0; i < g_bbSlots.size(); ++i) {
        if (g_bbSlots[i].dc && g_bbSlots[i].w == w && g_bbSlots[i].h == h) {
            BbSlot slot = g_bbSlots[i];
            g_bbSlots.erase(g_bbSlots.begin() + i);
            g_bbSlots.push_back(slot);
            dc = slot.dc;
            bmp = slot.bmp;
            return true;
        }
    }
    screen = GetDC(hw);
    if (!screen) return false;
    dc = CreateCompatibleDC(screen);
    bmp = CreateCompatibleBitmap(screen, w, h);
    if (!dc || !bmp) { End(); return false; }
    SelectObject(dc, bmp);
    if (g_bbSlots.size() >= 4) {
        BbSlot& o = g_bbSlots.front();
        if (o.dc) DeleteDC(o.dc);
        if (o.bmp) DeleteObject(o.bmp);
        g_bbSlots.pop_front();
    }
    BbSlot ns;
    ns.dc = dc;
    ns.bmp = bmp;
    ns.w = w;
    ns.h = h;
    g_bbSlots.push_back(ns);
    return true;
}

void BackBuffer::End() {
    if (screen && hwnd) ReleaseDC(hwnd, screen);
    bmp = nullptr;
    old = nullptr;
    dc = nullptr;
    screen = nullptr;
    hwnd = nullptr;
}
