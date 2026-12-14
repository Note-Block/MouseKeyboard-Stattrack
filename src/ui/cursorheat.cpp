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

// ---------------------------------------------------------------- 画笔（Photoshop 软圆笔）
// u = 距离 / 半径。u <= hard 时满强度，hard 到 1 之间按余弦从 1 平滑降到 0。
// 关键点：权重只看「到圆心的距离」，所以形状是圆，不是可分离模糊那样的方。
constexpr double kPi = 3.14159265358979323846;

double BrushWeight(double u, double hard) {
    if (u >= 1.0) return 0.0;
    if (u <= hard) return 1.0;
    const double t = (u - hard) / std::max(1e-6, 1.0 - hard);
    return 0.5 * (1.0 + std::cos(t * kPi));
}

// ---------------------------------------------------------------- 热力位图缓存
struct Cache {
    uint32_t dayKey = 0;
    bool     move = false;
    int      range = -1, hardness = -1, radiusCells = -1, mode = -1;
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
    // 在「格分辨率」上用软圆笔逐个盖印，最后双线性上采样到 kRes 倍画布
    constexpr int kRes = 2;
    const int rCells = std::max(1, p.range / v.cellPx);
    if (g_cache.dc && g_cache.dayKey == p.dayKey && g_cache.move == p.move &&
        g_cache.range == p.range && g_cache.hardness == p.hardness && g_cache.stamp == stamp &&
        g_cache.radiusCells == rCells && g_cache.bg == theme::HeatAt(1.0) &&
        g_cache.mode == p.mode) {
        return &g_cache;
    }

    const uint32_t* grid = p.move ? v.move : v.click;
    const size_t cells = (size_t)v.w * v.h;

    const double hard = std::clamp(p.hardness, 0, 100) / 100.0;

    // 画笔权重表：直径 2r+1，圆外为 0
    const int kD = 2 * rCells + 1;
    std::vector<double> wtab((size_t)kD * kD, 0.0);
    for (int dy = -rCells; dy <= rCells; ++dy) {
        for (int dx = -rCells; dx <= rCells; ++dx) {
            const double u = std::sqrt((double)(dx * dx + dy * dy)) / (double)rCells;
            wtab[(size_t)(dy + rCells) * kD + (dx + rCells)] = BrushWeight(u, hard);
        }
    }

    // 逐个格盖印累加（非零格才有代价，稀疏数据很快）
    std::vector<double> final(cells, 0.0);
    for (int gy = 0; gy < v.h; ++gy) {
        const uint32_t* gros = &grid[(size_t)gy * v.w];
        for (int gx = 0; gx < v.w; ++gx) {
            const uint32_t c = gros[gx];
            if (!c) continue;
            const int y0 = std::max(0, gy - rCells), y1 = std::min(v.h - 1, gy + rCells);
            const int x0 = std::max(0, gx - rCells), x1 = std::min(v.w - 1, gx + rCells);
            for (int y = y0; y <= y1; ++y) {
                const double* wrow = &wtab[(size_t)(y - gy + rCells) * kD + rCells];
                double* drow = &final[(size_t)y * v.w];
                for (int x = x0; x <= x1; ++x) {
                    const double wv = wrow[x - gx];
                    if (wv > 0.0) drow[x] += (double)c * wv;
                }
            }
        }
    }

    double maxV = 0.0;
    for (size_t i = 0; i < cells; ++i)
        if (final[i] > maxV) maxV = final[i];

    const int bw = v.w * kRes, bh = v.h * kRes;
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
    // 曲线在截断点的取值：先把底部抬到背景色，避免阈值处出现硬边
    double curveEps = 0.0;
    if (maxV > 0) {
        const double ue = std::clamp(eps / maxV, 0.0, 1.0);
        switch (p.mode) {
            case 1: curveEps = std::sqrt(ue); break;
            case 2: curveEps = std::pow(ue, 0.25); break;
            case 3: curveEps = std::log(1.0 + eps) / std::log(1.0 + maxV); break;
            default: curveEps = ue; break;
        }
    }
    const double invCurve = 1.0 / std::max(1e-9, 1.0 - curveEps);
    const double inv = 1.0 / (double)kRes;
    for (int by = 0; by < bh; ++by) {
        const double fy = std::clamp((by + 0.5) * inv - 0.5, 0.0, (double)(v.h - 1));
        const int y0 = (int)fy, y1 = std::min(y0 + 1, v.h - 1);
        const double wy = fy - y0;
        const double* r0 = &final[(size_t)y0 * v.w];
        const double* r1 = &final[(size_t)y1 * v.w];
        uint32_t* out = px + (size_t)by * bw;
        for (int bx = 0; bx < bw; ++bx) {
            const double fx = std::clamp((bx + 0.5) * inv - 0.5, 0.0, (double)(v.w - 1));
            const int x0 = (int)fx, x1 = std::min(x0 + 1, v.w - 1);
            const double wx = fx - x0;
            const double a = r0[x0] + (r0[x1] - r0[x0]) * wx;
            const double b = r1[x0] + (r1[x1] - r1[x0]) * wx;
            const double d = (maxV <= 0) ? 0.0 : (a + (b - a) * wy);
            if (d <= eps) {
                out[bx] = bgPx;
                continue;
            }
            double t;
            if (p.mode == 3) {
                t = std::log(1.0 + d) / std::log(1.0 + maxV);   // 对数
            } else {
                const double u = std::clamp(d / maxV, 0.0, 1.0);
                t = (p.mode == 1) ? std::sqrt(u) : (p.mode == 2) ? std::pow(u, 0.25) : u;
            }
            t = std::clamp((t - curveEps) * invCurve, 0.0, 1.0);
            COLORREF c = theme::HeatAt(1.0 - t);
            out[bx] = 0xFF000000u | ((uint32_t)GetRValue(c) << 16) | ((uint32_t)GetGValue(c) << 8) |
                      (uint32_t)GetBValue(c);
        }
    }

    g_cache.dayKey = p.dayKey;
    g_cache.move = p.move;
    g_cache.range = p.range;
    g_cache.hardness = p.hardness;
    g_cache.radiusCells = rCells;
    g_cache.mode = p.mode;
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
    } dctx{dst, cx, cy, scale, wx, wy, theme::Border, 1, 1};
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
