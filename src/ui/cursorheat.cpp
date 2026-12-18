#include "ui/cursorheat.h"

#include "store/cursor.h"
#include "ui/theme.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <utility>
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
    uint64_t builtTick = 0;
    // 增量更新用：累积场、上次网格计数、自动色阶的 gamma
    std::vector<double>   final;
    std::vector<uint32_t> snap;
    double gamma = 1.0;
    double maxV = 0.0;
    int gW = 0, gH = 0;
    uint32_t* bits = nullptr;
    uint64_t gammaTick = 0;
};

constexpr size_t kMaxCaches = 4;
std::deque<Cache> g_caches;
bool g_frozen = false;

void FreeCache(Cache& c) {
    if (c.dc && c.old) SelectObject(c.dc, c.old);
    if (c.dc) DeleteDC(c.dc);
    if (c.bmp) DeleteObject(c.bmp);
    c = Cache{};
}

void FreeAllCaches() {
    for (auto& c : g_caches) FreeCache(c);
    g_caches.clear();
}

// 整图着色（kRes=1，每格一个像素）
void ColorizeHeat(uint32_t* px, int w, int h, const std::vector<double>& fin, double maxV) {
    const COLORREF bg = theme::HeatAt(1.0);
    const uint32_t bgPx = 0xFF000000u | ((uint32_t)GetRValue(bg) << 16) |
                          ((uint32_t)GetGValue(bg) << 8) | (uint32_t)GetBValue(bg);
    constexpr int kLutN = 1024;
    COLORREF lut[kLutN];
    for (int i = 0; i < kLutN; ++i) lut[i] = theme::HeatAt(1.0 - (double)i / (double)(kLutN - 1));
    const double eps = maxV * 1e-4;
    for (int y = 0; y < h; ++y) {
        const double* row = &fin[(size_t)y * w];
        uint32_t* out = px + (size_t)y * w;
        for (int x = 0; x < w; ++x) {
            const double d = row[x];
            if (d <= eps) {
                out[x] = bgPx;
                continue;
            }
            double t = d / maxV;
            if (t < 0.0) t = 0.0;
            else if (t > 1.0) t = 1.0;
            const COLORREF c = lut[(int)(t * (double)(kLutN - 1) + 0.5)];
            out[x] = 0xFF000000u | ((uint32_t)GetRValue(c) << 16) |
                     ((uint32_t)GetGValue(c) << 8) | (uint32_t)GetBValue(c);
        }
    }
}

double ComputeAutoGamma(const uint32_t* grid, size_t cells) {
    std::vector<uint32_t> vals;
    vals.reserve(cells / 4);
    for (size_t i = 0; i < cells; ++i)
        if (grid[i]) vals.push_back(grid[i]);
    if (vals.empty()) return 1.0;
    const size_t mid = vals.size() / 2;
    std::nth_element(vals.begin(), vals.begin() + mid, vals.end());
    const double p50 = (double)vals[mid];
    uint32_t mx = 0;
    for (uint32_t x : vals) if (x > mx) mx = x;
    if (p50 > 0.0 && mx > 1) {
        double g = std::log(0.2) / std::log(p50 / (double)mx);
        g = std::clamp(g, 0.05, 1.0);
        return g;
    }
    return 1.0;
}

const Cache* HeatBitmap(const Params& p) {
    cursorstore::GridView v;
    if (!cursorstore::GetView(p.dayKey, v) || !v.valid || v.w <= 0 || v.h <= 0) {
        FreeAllCaches();
        return nullptr;
    }
    const uint64_t stamp = cursorstore::DataStamp();
    const int rCells = std::max(1, p.range / v.cellPx);
    // 每种参数单独缓存（移动/点击/切换 各一份），避免同帧多个热力图互相顶掉缓存
    int matchIdx = -1;
    for (size_t i = 0; i < g_caches.size(); ++i) {
        const Cache& c = g_caches[i];
        if (c.dc && c.dayKey == p.dayKey && c.move == p.move && c.range == p.range &&
            c.hardness == p.hardness && c.radiusCells == rCells && c.mode == p.mode &&
            c.bg == theme::HeatAt(1.0)) {
            matchIdx = (int)i;
            if (g_frozen || c.stamp == stamp) return &g_caches[i];
            break;
        }
    }

    const uint32_t* grid = p.move ? v.move : v.click;
    const size_t cells = (size_t)v.w * v.h;
    const int bw = v.w, bh = v.h;   // kRes = 1
    const double hard = std::clamp(p.hardness, 0, 100) / 100.0;
    Cache* cur = (matchIdx >= 0) ? &g_caches[matchIdx] : nullptr;

    // 画笔权重表（直径 2r+1，圆外为 0）
    const int kD = 2 * rCells + 1;
    std::vector<double> wtab((size_t)kD * kD, 0.0);
    for (int dy = -rCells; dy <= rCells; ++dy) {
        for (int dx = -rCells; dx <= rCells; ++dx) {
            const double u = std::sqrt((double)(dx * dx + dy * dy)) / (double)rCells;
            wtab[(size_t)(dy + rCells) * kD + (dx + rCells)] = BrushWeight(u, hard);
        }
    }

    // 自动色阶：gamma 约每 2 秒重算一次，其余沿用缓存里的值，避免每次重建都排序
    double gamma = cur ? cur->gamma : 1.0;
    bool gammaChanged = false;
    bool gammaDue = false;
    if (p.mode == 4) {
        const uint64_t now = GetTickCount64();
        gammaDue = !cur || now - cur->gammaTick >= 2000;
        if (gammaDue) {
            const double g = ComputeAutoGamma(grid, cells);
            if (cur) gammaChanged = (g != cur->gamma);
            gamma = g;
        }
    }
    auto compress = [&](double c) -> double {
        switch (p.mode) {
            case 1: return std::sqrt(c);
            case 2: return std::pow(c, 0.25);
            case 3: return std::log(1.0 + c);
            case 4: return std::pow(c, gamma);
            case 5: return std::log(1.0 + std::log(1.0 + c));
            default: return c;
        }
    };

    // 增量：已有同尺寸缓存、gamma 没变时，只对计数变化的格子打增量
    const bool canIncremental = cur && cur->bits && cur->gW == v.w && cur->gH == v.h &&
                                cur->final.size() == cells && cur->snap.size() == cells &&
                                !gammaChanged;
    if (canIncremental) {
        std::vector<double>& fin = cur->final;
        std::vector<uint32_t>& snap = cur->snap;
        for (int gy = 0; gy < v.h; ++gy) {
            const uint32_t* gros = &grid[(size_t)gy * v.w];
            uint32_t* srow = &snap[(size_t)gy * v.w];
            for (int gx = 0; gx < v.w; ++gx) {
                const uint32_t c = gros[gx];
                if (c == srow[gx]) continue;
                const double delta = compress((double)c) - compress((double)srow[gx]);
                srow[gx] = c;
                if (delta == 0.0) continue;
                const int y0 = std::max(0, gy - rCells), y1 = std::min(v.h - 1, gy + rCells);
                const int x0 = std::max(0, gx - rCells), x1 = std::min(v.w - 1, gx + rCells);
                for (int y = y0; y <= y1; ++y) {
                    const double* wrow = &wtab[(size_t)(y - gy + rCells) * kD + rCells];
                    double* drow = &fin[(size_t)y * v.w];
                    for (int x = x0; x <= x1; ++x) drow[x] += delta * wrow[x - gx];
                }
            }
        }
        double maxV = 0.0;
        for (size_t i = 0; i < cells; ++i)
            if (fin[i] > maxV) maxV = fin[i];
        cur->maxV = maxV;
        ColorizeHeat(cur->bits, bw, bh, fin, maxV);
        cur->stamp = stamp;
        cur->builtTick = GetTickCount64();
        if (gammaDue) cur->gammaTick = cur->builtTick;
        return cur;
    }

    // 全量重建
    std::vector<double> fin(cells, 0.0);
    for (int gy = 0; gy < v.h; ++gy) {
        const uint32_t* gros = &grid[(size_t)gy * v.w];
        for (int gx = 0; gx < v.w; ++gx) {
            const uint32_t c = gros[gx];
            if (!c) continue;
            const int y0 = std::max(0, gy - rCells), y1 = std::min(v.h - 1, gy + rCells);
            const int x0 = std::max(0, gx - rCells), x1 = std::min(v.w - 1, gx + rCells);
            const double cc = compress((double)c);
            for (int y = y0; y <= y1; ++y) {
                const double* wrow = &wtab[(size_t)(y - gy + rCells) * kD + rCells];
                double* drow = &fin[(size_t)y * v.w];
                for (int x = x0; x <= x1; ++x) drow[x] += cc * wrow[x - gx];
            }
        }
    }
    double maxV = 0.0;
    for (size_t i = 0; i < cells; ++i)
        if (fin[i] > maxV) maxV = fin[i];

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
    ColorizeHeat(px, bw, bh, fin, maxV);

    Cache nc;
    nc.dayKey = p.dayKey;
    nc.move = p.move;
    nc.range = p.range;
    nc.hardness = p.hardness;
    nc.radiusCells = rCells;
    nc.mode = p.mode;
    nc.stamp = stamp;
    nc.bg = theme::HeatAt(1.0);
    nc.bmp = bmp;
    nc.dc = dc;
    nc.old = old;
    nc.w = bw;
    nc.h = bh;
    nc.builtTick = GetTickCount64();
    nc.final = std::move(fin);
    nc.snap.assign(grid, grid + cells);
    nc.gamma = gamma;
    nc.maxV = maxV;
    nc.gW = v.w;
    nc.gH = v.h;
    nc.bits = px;
    nc.gammaTick = (p.mode == 4 && gammaDue) ? nc.builtTick : (cur ? cur->gammaTick : 0);

    if (matchIdx >= 0) {
        FreeCache(g_caches[matchIdx]);
        g_caches[matchIdx] = std::move(nc);
        return &g_caches[matchIdx];
    }
    if (g_caches.size() >= kMaxCaches) {
        FreeCache(g_caches.front());
        g_caches.pop_front();
    }
    g_caches.push_back(std::move(nc));
    return &g_caches.back();
}

// ---------------------------------------------------------------- 视图缓存
// 记录每个面板尺寸下已经缩放好的热力位图，重绘时直接贴图，
// 避免每帧都从 2276x1474 的源位图 HALFTONE 缩放（一次 6ms）。
struct ViewCache {
    uint32_t dayKey = 0;
    bool move = false;
    int range = 0, hardness = 0, mode = 0;
    uint64_t stamp = 0;
    int zoomKey = 0, offX = 0, offY = 0;
    int w = 0, h = 0;
    COLORREF bg = 0;
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
};
constexpr size_t kMaxViews = 4;
std::deque<ViewCache> g_views;

void FreeView(ViewCache& c) {
    if (c.dc) DeleteDC(c.dc);
    if (c.bmp) DeleteObject(c.bmp);
    c = ViewCache{};
}

void FreeAllViews() {
    for (auto& v : g_views) FreeView(v);
    g_views.clear();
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
            const int vw = rc.right - rc.left, vh = rc.bottom - rc.top;
            if (d.right > d.left && d.bottom > d.top && vw > 0 && vh > 0) {
                const int zoomKey = (int)lround(std::clamp(zoom, 0.01, 8.0) * 1000.0);
                const int offX = (int)offset.x, offY = (int)offset.y;
                ViewCache* hit = nullptr;
                for (auto& c : g_views) {
                    if (c.dc && c.dayKey == hb->dayKey && c.move == hb->move &&
                        c.range == hb->range && c.hardness == hb->hardness &&
                        c.mode == hb->mode && c.stamp == hb->stamp && c.zoomKey == zoomKey &&
                        c.offX == offX && c.offY == offY && c.w == vw && c.h == vh &&
                        c.bg == hb->bg) {
                        hit = &c;
                        break;
                    }
                }
                if (!hit) {
                    HDC mem = CreateCompatibleDC(dst);
                    HBITMAP bmp = mem ? CreateCompatibleBitmap(dst, vw, vh) : nullptr;
                    if (mem && bmp) {
                        SelectObject(mem, bmp);
                        FillRectC(mem, {0, 0, vw, vh}, theme::HeatAt(1.0));
                        RECT dd = {d.left - rc.left, d.top - rc.top, d.right - rc.left,
                                   d.bottom - rc.top};
                        SetStretchBltMode(mem, HALFTONE);
                        SetBrushOrgEx(mem, 0, 0, nullptr);
                        StretchBlt(mem, dd.left, dd.top, dd.right - dd.left, dd.bottom - dd.top,
                                   hb->dc, 0, 0, hb->w, hb->h, SRCCOPY);
                        if (g_views.size() >= kMaxViews) {
                            FreeView(g_views.front());
                            g_views.pop_front();
                        }
                        ViewCache nc;
                        nc.dayKey = hb->dayKey;
                        nc.move = hb->move;
                        nc.range = hb->range;
                        nc.hardness = hb->hardness;
                        nc.mode = hb->mode;
                        nc.stamp = hb->stamp;
                        nc.zoomKey = zoomKey;
                        nc.offX = offX;
                        nc.offY = offY;
                        nc.w = vw;
                        nc.h = vh;
                        nc.bg = hb->bg;
                        nc.dc = mem;
                        nc.bmp = bmp;
                        g_views.push_back(nc);
                        hit = &g_views.back();
                    } else {
                        if (mem) DeleteDC(mem);
                        if (bmp) DeleteObject(bmp);
                    }
                }
                if (hit) BitBlt(dst, rc.left, rc.top, vw, vh, hit->dc, 0, 0, SRCCOPY);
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

void SetFrozen(bool frozen) { g_frozen = frozen; }

void ClearCaches() {
    FreeAllViews();
    FreeAllCaches();
}

} // namespace cursorheat
