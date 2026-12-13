#include "ui/cursorheat.h"

#include "store/cursor.h"
#include "ui/theme.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace cursorheat {
namespace {

// ---------------------------------------------------------------- 世界范围
RECT MonitorsUnion() {
    struct Acc {
        RECT r{};
        bool init = false;
    } a;
    auto cb = [](HMONITOR h, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* acc = (Acc*)lp;
        MONITORINFO mi = {sizeof(mi)};
        if (h && GetMonitorInfoW(h, &mi)) {
            const RECT& m = mi.rcMonitor;
            if (!acc->init) {
                acc->r = m;
                acc->init = true;
            } else {
                acc->r.left = std::min(acc->r.left, m.left);
                acc->r.top = std::min(acc->r.top, m.top);
                acc->r.right = std::max(acc->r.right, m.right);
                acc->r.bottom = std::max(acc->r.bottom, m.bottom);
            }
        }
        return TRUE;
    };
    EnumDisplayMonitors(nullptr, nullptr, cb, (LPARAM)&a);
    return a.init ? a.r : RECT{0, 0, 1920, 1080};
}

// ---------------------------------------------------------------- 盒式模糊（uint64，可分离）
void BoxBlur(const std::vector<uint64_t>& src, std::vector<uint64_t>& dst, int w, int h, int r) {
    if (r <= 0) {
        dst = src;
        return;
    }
    dst.assign(src.size(), 0);
    const uint64_t div = (uint64_t)(2 * r + 1);
    // 水平
    for (int y = 0; y < h; ++y) {
        const uint64_t* row = &src[(size_t)y * w];
        uint64_t* out = &dst[(size_t)y * w];
        uint64_t acc = 0;
        for (int i = -r; i <= r; ++i) acc += row[std::clamp(i, 0, w - 1)];
        for (int x = 0; x < w; ++x) {
            out[x] = acc / div;
            int xa = std::clamp(x - r, 0, w - 1);
            int xb = std::clamp(x + r + 1, 0, w - 1);
            acc += row[xb] - row[xa];
        }
    }
    // 垂直
    for (int x = 0; x < w; ++x) {
        uint64_t acc = 0;
        for (int i = -r; i <= r; ++i) acc += dst[(size_t)std::clamp(i, 0, h - 1) * w + x];
        for (int y = 0; y < h; ++y) {
            uint64_t v = acc / div;
            acc -= dst[(size_t)std::clamp(y - r, 0, h - 1) * w + x];
            acc += dst[(size_t)std::clamp(y + r + 1, 0, h - 1) * w + x];
            dst[(size_t)y * w + x] = v;
        }
    }
}

// ---------------------------------------------------------------- 热力位图缓存
struct Cache {
    uint32_t dayKey = 0;
    bool     move = false;
    int      range = -1, hardness = -1;
    uint64_t stamp = 0;
    HDC      dc = nullptr;
    HBITMAP  bmp = nullptr;
    HGDIOBJ  old = nullptr;
    int      w = 0, h = 0;
};
Cache g_cache;

void FreeCache() {
    if (g_cache.dc && g_cache.old) SelectObject(g_cache.dc, g_cache.old);
    if (g_cache.dc) DeleteDC(g_cache.dc);
    if (g_cache.bmp) DeleteObject(g_cache.bmp);
    g_cache = Cache{};
}

const Cache* HeatBitmap(const Params& p) {
    cursorstore::GridView v;
    if (!cursorstore::GetView(p.dayKey, v) || !v.valid || v.w <= 0 || v.h <= 0) {
        FreeCache();
        return nullptr;
    }
    const uint64_t stamp = cursorstore::DataStamp();
    if (g_cache.dc && g_cache.dayKey == p.dayKey && g_cache.move == p.move &&
        g_cache.range == p.range && g_cache.hardness == p.hardness && g_cache.stamp == stamp) {
        return &g_cache;
    }

    const uint32_t* grid = p.move ? v.move : v.click;
    const size_t cells = (size_t)v.w * v.h;

    const int r = std::max(1, p.range / v.cellPx);        // 实心圆半径（格）
    const int rSoft = std::max(1, r / 2);                 // 软边半径（格）

    std::vector<uint64_t> density(cells);
    for (size_t i = 0; i < cells; ++i) density[i] = (uint64_t)grid[i];

    std::vector<uint64_t> hard, soft, tmp;
    BoxBlur(density, hard, v.w, v.h, r);                  // 1 遍 = 实心
    BoxBlur(density, tmp, v.w, v.h, rSoft);
    BoxBlur(tmp, soft, v.w, v.h, rSoft);                  // 2 遍 = 线性过渡

    const double h = std::clamp(p.hardness, 0, 100) / 100.0;
    uint64_t maxV = 0;
    std::vector<uint64_t> final(cells);
    for (size_t i = 0; i < cells; ++i) {
        final[i] = (uint64_t)(hard[i] * h + soft[i] * (1.0 - h) + 0.5);
        if (final[i] > maxV) maxV = final[i];
    }

    FreeCache();
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = v.w;
    bi.bmiHeader.biHeight = -v.h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) return nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) {
        DeleteObject(bmp);
        return nullptr;
    }
    HGDIOBJ old = SelectObject(dc, bmp);
    uint32_t* px = (uint32_t*)bits;

    if (maxV == 0) {
        memset(px, 0, cells * 4);
    } else {
        for (size_t i = 0; i < cells; ++i) {
            uint64_t d = final[i];
            if (d == 0) {
                px[i] = 0;   // 无数据：透明，不上色
                continue;
            }
            double t = (double)d / (double)maxV;   // 1 = 最热
            COLORREF c = theme::HeatAt(1.0 - t);  // 最热→pos0，最冷→pos1
            int R = GetRValue(c), G = GetGValue(c), B = GetBValue(c);
            px[i] = 0xFF000000u | ((uint32_t)R << 16) | ((uint32_t)G << 8) | (uint32_t)B;
        }
    }

    g_cache.dayKey = p.dayKey;
    g_cache.move = p.move;
    g_cache.range = p.range;
    g_cache.hardness = p.hardness;
    g_cache.stamp = stamp;
    g_cache.bmp = bmp;
    g_cache.dc = dc;
    g_cache.old = old;
    g_cache.w = v.w;
    g_cache.h = v.h;
    return &g_cache;
}

// ---------------------------------------------------------------- 虚线矩形
void DashedRect(HDC dc, const RECT& r, COLORREF c, int dash, int gap) {
    HPEN pen = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ old = SelectObject(dc, pen);
    auto dashSeg = [&](int x1, int y1, int x2, int y2) {
        double dx = x2 - x1, dy = y2 - y1;
        double len = std::hypot(dx, dy);
        if (len <= 0) return;
        int n = std::max(1, (int)(len / (dash + gap)));
        for (int i = 0; i < n; ++i) {
            double a = (double)i * (dash + gap) / len;
            double b = std::min(1.0, ((double)i * (dash + gap) + dash) / len);
            MoveToEx(dc, (int)lround(x1 + dx * a), (int)lround(y1 + dy * a), nullptr);
            LineTo(dc, (int)lround(x1 + dx * b), (int)lround(y1 + dy * b));
        }
    };
    dashSeg(r.left, r.top, r.right, r.top);
    dashSeg(r.right, r.top, r.right, r.bottom);
    dashSeg(r.right, r.bottom, r.left, r.bottom);
    dashSeg(r.left, r.bottom, r.left, r.top);
    SelectObject(dc, old);
    DeleteObject(pen);
}

} // namespace

RECT WorldRect(const Params& p) {
    RECT world = MonitorsUnion();
    cursorstore::GridView v;
    if (cursorstore::GetView(p.dayKey, v) && v.valid) {
        RECT g = {v.originX, v.originY, v.originX + v.w * v.cellPx, v.originY + v.h * v.cellPx};
        world.left = std::min(world.left, g.left);
        world.top = std::min(world.top, g.top);
        world.right = std::max(world.right, g.right);
        world.bottom = std::max(world.bottom, g.bottom);
    }
    if (world.right <= world.left) world.right = world.left + 1920;
    if (world.bottom <= world.top) world.bottom = world.top + 1080;
    return world;
}

void Paint(HDC dst, const RECT& rc, const Params& p, double zoom, POINT offset) {
    FillRectC(dst, rc, theme::Bg);

    // 裁剪到面板，避免平移缩放时把显示器虚线/热力画到面板外
    const int save = SaveDC(dst);
    IntersectClipRect(dst, rc.left, rc.top, rc.right, rc.bottom);

    const RECT world = WorldRect(p);
    const double worldW = world.right - world.left;
    const double worldH = world.bottom - world.top;
    const double panelW = rc.right - rc.left;
    const double panelH = rc.bottom - rc.top;
    const double margin = 16.0;
    double scale = std::min((panelW - 2 * margin) / worldW, (panelH - 2 * margin) / worldH);
    scale *= std::max(0.05, zoom);
    const double cx = rc.left + panelW / 2.0 + offset.x;
    const double cy = rc.top + panelH / 2.0 + offset.y;
    const double wx = (world.left + world.right) / 2.0;
    const double wy = (world.top + world.bottom) / 2.0;

    auto tx = [&](int x) { return (int)lround(cx + (x - wx) * scale); };
    auto ty = [&](int y) { return (int)lround(cy + (y - wy) * scale); };

    // 显示器虚线框
    struct DrawCtx {
        HDC dc;
        double cx, cy, scale, wx, wy;
        COLORREF c;
        int dash, gap;
    } dctx{dst, cx, cy, scale, wx, wy, theme::Border, 6, 4};
    auto drawMon = [](HMONITOR h, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* d = (DrawCtx*)lp;
        MONITORINFO mi = {sizeof(mi)};
        if (h && GetMonitorInfoW(h, &mi)) {
            const RECT& m = mi.rcMonitor;
            RECT s = {(int)lround(d->cx + (m.left - d->wx) * d->scale),
                      (int)lround(d->cy + (m.top - d->wy) * d->scale),
                      (int)lround(d->cx + (m.right - d->wx) * d->scale),
                      (int)lround(d->cy + (m.bottom - d->wy) * d->scale)};
            DashedRect(d->dc, s, d->c, d->dash, d->gap);
        }
        return TRUE;
    };
    EnumDisplayMonitors(nullptr, nullptr, drawMon, (LPARAM)&dctx);

    // 热力
    const Cache* hb = HeatBitmap(p);
    if (hb && hb->dc) {
        cursorstore::GridView v;
        if (cursorstore::GetView(p.dayKey, v) && v.valid) {
            RECT g = {v.originX, v.originY, v.originX + v.w * v.cellPx,
                      v.originY + v.h * v.cellPx};
            RECT d = {tx(g.left), ty(g.top), tx(g.right), ty(g.bottom)};
            if (d.right > d.left && d.bottom > d.top) {
                BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
                AlphaBlend(dst, d.left, d.top, d.right - d.left, d.bottom - d.top, hb->dc, 0, 0,
                           hb->w, hb->h, bf);
            }
        }
    }

    RestoreDC(dst, save);
}

} // namespace cursorheat
