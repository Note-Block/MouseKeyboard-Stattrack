#include "ui/appicon.h"

#include "ui/theme.h"

#include <map>

namespace appicon {
namespace {

constexpr double kDesign  = 256.0;
constexpr int    kBorder  = 3;   // 画布外框
constexpr int    kStroke  = 3;   // 每格内描边
constexpr int    kGap     = 2;   // 格子间距
constexpr int    kCell    = 64;  // 格子边长（设计基准）

// 各格子在热力图色带上的位置
constexpr int kPos1 = 70, kPos2 = 85, kPos3 = 75;
constexpr int kPos4 = 100, kPos5 = 0, kPos6 = 30;
constexpr int kPos7 = 60, kPos9 = 80;

const int kSizes[] = {16, 20, 24, 32, 40, 48, 64, 96, 128, 256};

struct Canvas {
    int              w = 0, h = 0;
    std::vector<uint32_t> px;

    void Init(int size) {
        w = h = size;
        px.assign((size_t)size * size, 0xFF000000u);
    }

    void Rect(int x0, int y0, int x1, int y1, COLORREF c) {
        x0 = std::max(0, x0);
        y0 = std::max(0, y0);
        x1 = std::min(w, x1);
        y1 = std::min(h, y1);
        if (x0 >= x1 || y0 >= y1) return;
        // 32bpp DIB 的内存顺序是 B,G,R,A
        uint32_t v = 0xFF000000u | ((uint32_t)GetRValue(c) << 16) | ((uint32_t)GetGValue(c) << 8) |
                     (uint32_t)GetBValue(c);
        for (int y = y0; y < y1; ++y) {
            uint32_t* row = px.data() + (size_t)y * w;
            for (int x = x0; x < x1; ++x) row[x] = v;
        }
    }
};

std::map<int, HICON> g_icons;

HICON ToIcon(const Canvas& cv, int size) {
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hbm = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hbm || !bits) return nullptr;
    std::memcpy(bits, cv.px.data(), (size_t)size * size * 4);

    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii = {};
    ii.fIcon = TRUE;
    ii.hbmColor = hbm;
    ii.hbmMask = mask;
    HICON h = CreateIconIndirect(&ii);
    DeleteObject(hbm);
    if (mask) DeleteObject(mask);
    return h;
}

// 按目标尺寸画一张图标
void Paint(int size, Canvas& cv) {
    double k = size / kDesign;
    int border = std::max(1, (int)lround(kBorder * k));
    int stroke = std::max(1, (int)lround(kStroke * k));
    int gap = std::max(1, (int)lround(kGap * k));
    int cell = std::max(2, (int)lround(kCell * k));

    int inner = size - 2 * border;
    int need = 3 * cell + 2 * gap;
    if (need > inner) { // 小尺寸：压缩格子，保证能塞进内区
        cell = std::max(1, (inner - 2 * gap) / 3);
        need = 3 * cell + 2 * gap;
    }
    int off = border + std::max(0, (inner - need) / 2);

    cv.Init(size);
    cv.Rect(0, 0, size, size, theme::Border);                          // 外框
    cv.Rect(border, border, size - border, size - border, theme::Bg);  // 内区底色

    auto cellRect = [&](int c, int r) {
        int x = off + c * (cell + gap);
        int y = off + r * (cell + gap);
        RECT rc = {x, y, x + cell, y + cell};
        return rc;
    };
    // 小尺寸改为纯色块，只保留 1px 间距来区分格子
    const bool useStroke = cell >= 8;
    auto drawCell = [&](const RECT& rc, int posPct) {
        COLORREF fill = theme::HeatAt(posPct / 100.0);
        if (!useStroke) {
            cv.Rect(rc.left, rc.top, rc.right, rc.bottom, fill);
            return;
        }
        cv.Rect(rc.left, rc.top, rc.right, rc.bottom, theme::Border); // 内描边
        cv.Rect(rc.left + stroke, rc.top + stroke, rc.right - stroke, rc.bottom - stroke, fill);
    };

    drawCell(cellRect(0, 0), kPos1);
    drawCell(cellRect(1, 0), kPos2);
    drawCell(cellRect(2, 0), kPos3);
    drawCell(cellRect(0, 1), kPos4);
    drawCell(cellRect(1, 1), kPos5);
    drawCell(cellRect(2, 1), kPos6);

    RECT merged = cellRect(0, 2);
    merged.right = cellRect(1, 2).right; // 7 8 合并
    drawCell(merged, kPos7);

    drawCell(cellRect(2, 2), kPos9);
}

HICON Pick(int want) {
    if (g_icons.empty()) return nullptr;
    auto it = g_icons.lower_bound(want);
    if (it == g_icons.end()) return g_icons.rbegin()->second;
    return it->second;
}

} // namespace

void Build() {
    for (auto& kv : g_icons)
        if (kv.second) DestroyIcon(kv.second);
    g_icons.clear();

    for (int s : kSizes) {
        Canvas cv;
        Paint(s, cv);
        HICON h = ToIcon(cv, s);
        if (h) g_icons[s] = h;
    }
}

void Destroy() {
    for (auto& kv : g_icons)
        if (kv.second) DestroyIcon(kv.second);
    g_icons.clear();
}

HICON ForSize(int px) { return Pick(px); }

HICON Big() {
    UINT dpi = GetDpiForSystem();
    int px = MulDiv(32, dpi ? (int)dpi : 96, 96);
    return Pick(px);
}

HICON Small() {
    UINT dpi = GetDpiForSystem();
    int px = MulDiv(16, dpi ? (int)dpi : 96, 96);
    return Pick(px);
}

void ApplyToWindow(HWND hwnd) {
    if (!hwnd) return;
    HICON big = Big();
    HICON small = Small();
    if (!big || !small) {
        HINSTANCE inst = GetModuleHandleW(nullptr);
        if (!big) big = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
        if (!small) small = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 16, 16, 0);
    }
    if (big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (small) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small);
}

} // namespace appicon
