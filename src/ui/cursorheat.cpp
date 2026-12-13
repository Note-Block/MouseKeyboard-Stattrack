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

// ---------------------------------------------------------------- 盒式模糊（double，可分离）
// 用 double 保留小数：点击只有 1~2 次，整数除法会把小计数归零导致热力消失
void BoxBlur(const std::vector<double>& src, std::vector<double>& dst, int w, int h, int r) {
    if (r <= 0) {
        dst = src;
        return;
    }
    dst.assign(src.size(), 0.0);
    const double div = (double)(2 * r + 1);
    // 水平：src -> dst
    for (int y = 0; y < h; ++y) {
        const double* row = &src[(size_t)y * w];
        double* out = &dst[(size_t)y * w];
        double acc = 0;
        for (int i = -r; i <= r; ++i) acc += row[std::clamp(i, 0, w - 1)];
        for (int x = 0; x < w; ++x) {
            out[x] = acc / div;
            int xa = std::clamp(x - r, 0, w - 1);
            int xb = std::clamp(x + r + 1, 0, w - 1);
            acc += row[xb] - row[xa];
        }
    }
    // 垂直：dst -> tmp（不能原地读 dst，否则会污染滑动窗口产生横纹）
    std::vector<double> tmp(src.size(), 0.0);
    for (int x = 0; x < w; ++x) {
        double acc = 0;
        for (int i = -r; i <= r; ++i) acc += dst[(size_t)std::clamp(i, 0, h - 1) * w + x];
        for (int y = 0; y < h; ++y) {
            tmp[(size_t)y * w + x] = acc / div;
            acc -= dst[(size_t)std::clamp(y - r, 0, h - 1) * w + x];
            acc += dst[(size_t)std::clamp(y + r + 1, 0, h - 1) * w + x];
        }
    }
    dst.swap(tmp);
}

// ---------------------------------------------------------------- 热力位图缓存
struct Cache {
    uint32_t dayKey = 0;
    bool     move = false;
    int      range = -1, hardness = -1, radiusCells = -1;
    uint64_t stamp = 0;
    COLORREF bg = 0;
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
    // 位图分辨率：每格 kRes 像素（提高分辨率，放大后不发糊/菱形）
    constexpr int kRes = 2;
    const int bw = v.w * kRes, bh = v.h * kRes;
    // 笔刷半径换算到位图像素（位图像素 = cellPx/kRes 物理像素）
    const int radiusPx = std::max(1, p.range * kRes / v.cellPx);
    if (g_cache.dc && g_cache.dayKey == p.dayKey && g_cache.move == p.move &&
        g_cache.range == p.range && g_cache.hardness == p.hardness && g_cache.stamp == stamp &&
        g_cache.radiusCells == radiusPx && g_cache.bg == theme::HeatAt(1.0)) {
        return &g_cache;
    }

    const uint32_t* grid = p.move ? v.move : v.click;
    // 展开到 bw×bh（每格 kRes×kRes 相同密度）
    std::vector<double> density((size_t)bw * bh, 0.0);
    for (int gy = 0; gy < v.h; ++gy) {
        for (int gx = 0; gx < v.w; ++gx) {
            double val = (double)grid[(size_t)gy * v.w + gx];
            for (int dy = 0; dy < kRes; ++dy) {
                double* row = &density[(size_t)(gy * kRes + dy) * bw + gx * kRes];
                for (int dx = 0; dx < kRes; ++dx) row[dx] = val;
            }
        }
    }

    const int r3 = std::max(1, radiusPx / 2);
    std::vector<double> hard, soft, t1, t2;
    BoxBlur(density, hard, bw, bh, radiusPx);   // 1 遍：实心
    BoxBlur(density, t1, bw, bh, r3);           // 3 遍：高斯近似（圆形，无菱形方角）
    BoxBlur(t1, t2, bw, bh, r3);
    BoxBlur(t2, soft, bw, bh, r3);

    const double h = std::clamp(p.hardness, 0, 100) / 100.0;
    double maxV = 0;
    std::vector<double> final((size_t)bw * bh);
    for (size_t i = 0; i < final.size(); ++i) {
        final[i] = hard[i] * h + soft[i] * (1.0 - h);
        if (final[i] > maxV) maxV = final[i];
    }

    FreeCache();
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = bw;
    bi.bmiHeader.biHeight = -bh;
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

    const COLORREF bg = theme::HeatAt(1.0);   // 无数据=最冷色
    const int bgR = GetRValue(bg), bgG = GetGValue(bg), bgB = GetBValue(bg);
    const uint32_t bgPx = 0xFF000000u | ((uint32_t)bgR << 16) | ((uint32_t)bgG << 8) | (uint32_t)bgB;
    const double eps = maxV * 1e-4;
    for (size_t i = 0; i < final.size(); ++i) {
        double d = (maxV <= 0) ? 0.0 : final[i];
        if (d <= eps) {
            px[i] = bgPx;
            continue;
        }
        double t = d / maxV;
        COLORREF c = theme::HeatAt(1.0 - t);
        int R = GetRValue(c), G = GetGValue(c), B = GetBValue(c);
        px[i] = 0xFF000000u | ((uint32_t)R << 16) | ((uint32_t)G << 8) | (uint32_t)B;
    }

    g_cache.dayKey = p.dayKey;
    g_cache.move = p.move;
    g_cache.range = p.range;
    g_cache.hardness = p.hardness;
    g_cache.radiusCells = radiusPx;
    g_cache.stamp = stamp;
    g_cache.bg = bg;
    g_cache.bmp = bmp;
    g_cache.dc = dc;
    g_cache.old = old;
    g_cache.w = bw;
    g_cache.h = bh;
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
    (void)p;
    RECT world = MonitorsUnion();
    InflateRect(&world, 64, 64);   // 少量边距，避免显示器虚线贴边
    if (world.right <= world.left) world.right = world.left + 1920;
    if (world.bottom <= world.top) world.bottom = world.top + 1080;
    return world;
}

void Paint(HDC dst, const RECT& rc, const Params& p, double zoom, POINT offset) {
    FillRectC(dst, rc, theme::HeatAt(1.0));   // 背景=热力图最冷色，冷色拖尾无缝

    // 裁剪到面板，避免平移缩放时把显示器虚线/热力画到面板外
    const int save = SaveDC(dst);
    IntersectClipRect(dst, rc.left, rc.top, rc.right, rc.bottom);

    const RECT world = WorldRect(p);
    const double worldW = world.right - world.left;
    const double worldH = world.bottom - world.top;
    const double panelW = rc.right - rc.left;
    const double panelH = rc.bottom - rc.top;
    const double margin = 16.0;
    const double baseScale = std::min((panelW - 2 * margin) / worldW, (panelH - 2 * margin) / worldH);
    double scale = baseScale * std::max(0.05, zoom);
    const double cx = rc.left + panelW / 2.0 + offset.x;
    const double cy = rc.top + panelH / 2.0 + offset.y;
    const double wx = (world.left + world.right) / 2.0;
    const double wy = (world.top + world.bottom) / 2.0;

    auto tx = [&](int x) { return (int)lround(cx + (x - wx) * scale); };
    auto ty = [&](int y) { return (int)lround(cy + (y - wy) * scale); };

    // 热力（先画，虚线画在其上）
    const Cache* hb = HeatBitmap(p);
    if (hb && hb->dc) {
        cursorstore::GridView v;
        if (cursorstore::GetView(p.dayKey, v) && v.valid) {
            RECT g = {v.originX, v.originY, v.originX + v.w * v.cellPx,
                      v.originY + v.h * v.cellPx};
            RECT d = {tx(g.left), ty(g.top), tx(g.right), ty(g.bottom)};
            if (d.right > d.left && d.bottom > d.top) {
                SetStretchBltMode(dst, HALFTONE);
                SetBrushOrgEx(dst, 0, 0, nullptr);
                StretchBlt(dst, d.left, d.top, d.right - d.left, d.bottom - d.top, hb->dc, 0, 0,
                           hb->w, hb->h, SRCCOPY);
            }
        }
    }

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

    RestoreDC(dst, save);
}

} // namespace cursorheat
