#include "theme.h"

static HFONT MakeFont(int dpi, int pt, bool bold, const wchar_t* face) {
    return CreateFontW(-MulDiv(pt, dpi, 72), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, face);
}

void CreateFonts(Fonts& f, int dpi) {
    DestroyFonts(f);
    if (dpi < 96) dpi = 96;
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

COLORREF Heat(double t, COLORREF cold, COLORREF hot) {
    if (!std::isfinite(t) || t <= 0) return cold;
    if (t >= 1) return hot;
    // 先到主色、再到浅蓝，低热度保持暗色
    if (t < 0.5) return Mix(cold, Primary, t * 2.0);
    return Mix(Primary, hot, (t - 0.5) * 2.0);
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

bool BackBuffer::Begin(HWND hw) {
    End();
    RECT rc;
    GetClientRect(hw, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return false;
    hwnd = hw;
    screen = GetDC(hw);
    if (!screen) return false;
    dc = CreateCompatibleDC(screen);
    bmp = CreateCompatibleBitmap(screen, w, h);
    if (!dc || !bmp) { End(); return false; }
    old = (HBITMAP)SelectObject(dc, bmp);
    return true;
}

void BackBuffer::End() {
    if (dc && old) SelectObject(dc, old);
    if (bmp) DeleteObject(bmp);
    if (dc) DeleteDC(dc);
    if (screen && hwnd) ReleaseDC(hwnd, screen);
    bmp = nullptr;
    old = nullptr;
    dc = nullptr;
    screen = nullptr;
    hwnd = nullptr;
}
