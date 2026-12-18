#include "ui/layoutui.h"

#include "ui/panelayout.h"
#include "ui/ui.h"
#include "ui/theme.h"
#include "ui/appicon.h"
#include "ui/cursorheat.h"
#include "core/util.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "msimg32.lib")

namespace layoutui {
namespace {

constexpr const wchar_t* kClass = L"MKStat_Layout";
constexpr int kPctEditX = 1001;
constexpr int kPctEditY = 1002;

HWND g_hwnd = nullptr;
HWND g_owner = nullptr;
HINSTANCE g_inst = nullptr;
int g_dpi = 96;
double g_s = 1.0;
int g_W = 0, g_H = 0;
Fonts g_fonts;

std::vector<panelayout::Module> g_work;
int g_sel = -1;

// 缩放百分比输入框
HWND g_edPctX = nullptr;
HWND g_edPctY = nullptr;
HBRUSH g_editBrush = nullptr;
bool g_syncingEdits = false;

// 视图：布局坐标 → 窗口像素
double g_scale = 1.0;
double g_ox = 0.0, g_oy = 0.0;

RECT g_listRect = {}, g_canvasRect = {}, g_setRect = {};
RECT g_btnSave = {};
RECT g_btnPreset = {};
std::vector<RECT> g_typeRects;

int S(int v) { return (int)lround(v * g_s); }

int VX(double lx) { return (int)lround(g_ox + lx * g_scale); }
int VY(double ly) { return (int)lround(g_oy + ly * g_scale); }
double LX(int px) { return (px - g_ox) / g_scale; }
double LY(int py) { return (py - g_oy) / g_scale; }

RECT ViewRect(const panelayout::Module& m) {
    panelayout::Box b;
    if (!panelayout::RectOf(m, b)) return RECT{0, 0, 0, 0};
    return RECT{VX(b.left), VY(b.top), VX(b.right), VY(b.bottom)};
}

// ---------------------------------------------------------------- 命中与命中码
enum EKind { kNone = 0, kList = 1, kSave = 3, kVariant = 4, kLock = 5, kModule = 6, kHandle = 7, kPreset = 8 };
struct EHit {
    int kind = kNone;
    int idx = 0;
};

EHit g_hover;

// ---------------------------------------------------------------- 拖拽状态
enum DragMode { kDragNone = 0, kDragNew, kDragMove, kDragResize, kDragPan };
DragMode g_drag = kDragNone;
int g_dragType = 0;
int g_dragCorner = 0;
POINT g_dragStart = {0, 0};
panelayout::Module g_dragOrig;
double g_panOx = 0.0, g_panOy = 0.0;
bool g_ghostValid = false;
panelayout::Module g_ghost;
bool g_overList = false;
bool g_guideX = false, g_guideY = false;
double g_guideXv = 0.0, g_guideYv = 0.0;

HWND g_ph = nullptr;   // 布局预设窗口
void OpenPresets();

// ---------------------------------------------------------------- 预览位图缓存
// 布局编辑器重绘很频繁，缓存每个元素在当前像素尺寸下的结果，避免每次重绘都
// 重新画键帽、文字和热力图（热力图缩放一次很贵）。
struct Preview {
    int type = 0, variant = 0;
    int w = 0, h = 0;
    uint32_t day = 0;
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
};
std::deque<Preview> g_previews;

void ClearPreviews() {
    for (auto& p : g_previews) {
        if (p.dc) DeleteDC(p.dc);
        if (p.bmp) DeleteObject(p.bmp);
    }
    g_previews.clear();
}

void DrawPreview(HDC dst, const RECT& rc, int type, int variant, uint32_t day) {
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;
    for (const auto& p : g_previews) {
        if (p.type == type && p.variant == variant && p.w == w && p.h == h && p.day == day) {
            BitBlt(dst, rc.left, rc.top, w, h, p.dc, 0, 0, SRCCOPY);
            return;
        }
    }
    if (g_previews.size() >= 48) {
        Preview& o = g_previews.front();
        if (o.dc) DeleteDC(o.dc);
        if (o.bmp) DeleteObject(o.bmp);
        g_previews.pop_front();
    }
    Preview p;
    p.type = type;
    p.variant = variant;
    p.w = w;
    p.h = h;
    p.day = day;
    p.dc = CreateCompatibleDC(dst);
    p.bmp = p.dc ? CreateCompatibleBitmap(dst, w, h) : nullptr;
    if (!p.dc || !p.bmp) {
        if (p.dc) DeleteDC(p.dc);
        if (p.bmp) DeleteObject(p.bmp);
        return;
    }
    SelectObject(p.dc, p.bmp);
    ui::PaintModulePreview(p.dc, type, variant, RECT{0, 0, w, h}, day);
    g_previews.push_back(p);
    BitBlt(dst, rc.left, rc.top, w, h, g_previews.back().dc, 0, 0, SRCCOPY);
}

// 缩放拖动时先把原尺寸预览拉伸显示，松手后再重新渲染，避免每一帧都重画内容
HDC g_dragPrevDc = nullptr;
HBITMAP g_dragPrevBmp = nullptr;
int g_dragPrevW = 0, g_dragPrevH = 0;

void ClearDragPreview() {
    if (g_dragPrevDc) DeleteDC(g_dragPrevDc);
    if (g_dragPrevBmp) DeleteObject(g_dragPrevBmp);
    g_dragPrevDc = nullptr;
    g_dragPrevBmp = nullptr;
    g_dragPrevW = g_dragPrevH = 0;
}

void MakeDragPreview(int type, int variant, int w, int h, uint32_t day) {
    ClearDragPreview();
    if (w <= 0 || h <= 0) return;
    HDC screen = GetDC(nullptr);
    g_dragPrevDc = CreateCompatibleDC(screen);
    g_dragPrevBmp = g_dragPrevDc ? CreateCompatibleBitmap(screen, w, h) : nullptr;
    if (screen) ReleaseDC(nullptr, screen);
    if (!g_dragPrevDc || !g_dragPrevBmp) {
        ClearDragPreview();
        return;
    }
    SelectObject(g_dragPrevDc, g_dragPrevBmp);
    ui::PaintModulePreview(g_dragPrevDc, type, variant, RECT{0, 0, w, h}, day);
    g_dragPrevW = w;
    g_dragPrevH = h;
}

// ---------------------------------------------------------------- 右侧设置区几何
struct PaneGeom {
    std::vector<RECT> variants;
    RECT lockBox = {0, 0, 0, 0};
    RECT xField = {0, 0, 0, 0}, yField = {0, 0, 0, 0};
    RECT xLabel = {0, 0, 0, 0}, yLabel = {0, 0, 0, 0};
    int titleY = 0;
    int varLabelY = 0;
    int scaleLabelY = 0;
    int scaleValueY = 0;
    int lockY = 0;
    int hintY = 0;
    bool showY = false;
};

PaneGeom PaneRects() {
    PaneGeom g;
    g.titleY = g_setRect.top + S(14);
    g.varLabelY = g.titleY + S(30);
    int y = g.varLabelY + S(24);
    if (g_sel >= 0 && g_sel < (int)g_work.size()) {
        const auto& m = g_work[g_sel];
        const int vc = panelayout::VariantCount(m.type);
        const int x = g_setRect.left + S(12);
        const int xr = g_setRect.right - S(12);
        for (int i = 0; i < vc; ++i) {
            g.variants.push_back(RECT{x, y, xr, y + S(30)});
            y += S(36);
        }
        if (vc == 0) y += S(20);
        g.scaleLabelY = y + S(14);
        g.scaleValueY = g.scaleLabelY + S(22);
        const int fy = g.scaleValueY;
        const int fh = S(24);
        const int fw = S(58);
        if (m.type == panelayout::kKeyboard) {
            g.xField = RECT{x, fy, x + fw, fy + fh};
        } else {
            g.showY = true;
            g.xLabel = RECT{x, fy, x + S(14), fy + fh};
            g.xField = RECT{x + S(18), fy, x + S(18) + fw, fy + fh};
            const int yl = g.xField.right + S(30);
            g.yLabel = RECT{yl, fy, yl + S(14), fy + fh};
            g.yField = RECT{yl + S(18), fy, yl + S(18) + fw, fy + fh};
        }
        g.lockY = fy + fh + S(14);
        if (m.type != panelayout::kKeyboard)
            g.lockBox = RECT{x, g.lockY + S(5), x + S(18), g.lockY + S(23)};
        g.hintY = g.lockY + S(46);
    } else {
        g.scaleLabelY = y;
        g.scaleValueY = y;
        g.lockY = y;
        g.hintY = y;
    }
    return g;
}

void SyncEdits() {
    if (!g_edPctX || !g_edPctY) return;
    if (g_sel < 0 || g_sel >= (int)g_work.size()) {
        ShowWindow(g_edPctX, SW_HIDE);
        ShowWindow(g_edPctY, SW_HIDE);
        return;
    }
    const PaneGeom pg = PaneRects();
    const auto& m = g_work[g_sel];
    auto place = [&](HWND ed, const RECT& r, double v, bool show) {
        if (!show) {
            ShowWindow(ed, SW_HIDE);
            return;
        }
        MoveWindow(ed, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
        wchar_t buf[32];
        swprintf_s(buf, L"%.0f", v * 100.0);
        wchar_t cur[32] = {};
        GetWindowTextW(ed, cur, 32);
        if (wcscmp(cur, buf) != 0) {
            g_syncingEdits = true;
            SetWindowTextW(ed, buf);
            g_syncingEdits = false;
        }
        ShowWindow(ed, SW_SHOW);
    };
    place(g_edPctX, pg.xField, m.sx, true);
    place(g_edPctY, pg.yField, m.sy, pg.showY);
}

void ApplyEditPercent(bool isY) {
    if (g_sel < 0 || g_sel >= (int)g_work.size()) return;
    HWND ed = isY ? g_edPctY : g_edPctX;
    wchar_t buf[32] = {};
    GetWindowTextW(ed, buf, 32);
    if (buf[0] == 0) return;
    const int v = (int)wcstol(buf, nullptr, 10);
    if (v < 10 || v > 300) return;
    auto& m = g_work[g_sel];
    const double sc = v / 100.0;
    if (m.type == panelayout::kKeyboard || m.lock) {
        m.sx = sc;
        m.sy = sc;
    } else if (isY) {
        m.sy = sc;
    } else {
        m.sx = sc;
    }
    SyncEdits();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void CommitEdit(bool isY) {
    if (g_sel < 0 || g_sel >= (int)g_work.size()) return;
    HWND ed = isY ? g_edPctY : g_edPctX;
    wchar_t buf[32] = {};
    GetWindowTextW(ed, buf, 32);
    if (buf[0] == 0) {
        SyncEdits();
        return;
    }
    int v = (int)wcstol(buf, nullptr, 10);
    v = std::clamp(v, 10, 300);
    auto& m = g_work[g_sel];
    const double sc = v / 100.0;
    if (m.type == panelayout::kKeyboard || m.lock) {
        m.sx = sc;
        m.sy = sc;
    } else if (isY) {
        m.sy = sc;
    } else {
        m.sx = sc;
    }
    SyncEdits();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void CollectTargets(int exclude, std::vector<double>& tx, std::vector<double>& ty) {
    tx.clear();
    ty.clear();
    tx.push_back(0.0);
    ty.push_back(0.0);
    for (int i = 0; i < (int)g_work.size(); ++i) {
        if (i == exclude) continue;
        panelayout::Box b;
        if (!panelayout::FrameOf(g_work[i], b)) continue;
        tx.push_back(b.left);
        tx.push_back(b.right);
        ty.push_back(b.top);
        ty.push_back(b.bottom);
    }
}

// 候选边 e1/e2 吸附到 targets 中最近的一条；返回需要加的偏移与参考线
bool SnapEdges(double e1, double e2, const std::vector<double>& targets, double thresh,
               double& delta, double& guide) {
    bool found = false;
    double best = thresh;
    delta = 0.0;
    guide = 0.0;
    for (double e : {e1, e2}) {
        for (double t : targets) {
            double d = t - e;
            if (std::fabs(d) < best) {
                best = std::fabs(d);
                delta = d;
                guide = t;
                found = true;
            }
        }
    }
    return found;
}

bool UniformScale(const panelayout::Module& m) {
    return m.type == panelayout::kKeyboard || m.lock;
}

// 按角点拖动计算新尺寸；对侧角点固定为锚点，px/py 为鼠标在布局坐标中的位置
void ResizeFrom(const panelayout::Module& orig, int corner, double px, double py,
                panelayout::Module& out) {
    out = orig;
    panelayout::Box b;
    if (!panelayout::RectOf(orig, b)) return;
    double bw = 0.0, bh = 0.0;
    panelayout::BaseSize(orig.type, bw, bh);
    if (bw <= 0 || bh <= 0) return;
    const bool leftSide = (corner == 0 || corner == 3);
    const bool topSide = (corner == 0 || corner == 1);
    const double anchorX = leftSide ? b.right : b.left;
    const double anchorY = topSide ? b.bottom : b.top;
    double w = std::fabs(px - anchorX);
    double h = std::fabs(py - anchorY);
    const bool uniform = UniformScale(orig);
    if (uniform) {
        double sc = std::max(w / bw, h / bh);
        sc = std::clamp(sc, panelayout::kMinScale, panelayout::kMaxScale);
        w = bw * sc;
        h = bh * sc;
    } else {
        w = std::clamp(w, bw * panelayout::kMinScale, bw * panelayout::kMaxScale);
        h = std::clamp(h, bh * panelayout::kMinScale, bh * panelayout::kMaxScale);
    }
    const double x = leftSide ? anchorX - w : anchorX;
    const double y = topSide ? anchorY - h : anchorY;
    out.x = x;
    out.y = y;
    out.sx = w / bw;
    out.sy = h / bh;
    if (uniform) out.sy = out.sx;
}

void FitView() {
    double l = 0.0, t = 0.0, r = 0.0, b = 0.0;
    bool any = false;
    for (const auto& m : g_work) {
        panelayout::Box bb;
        if (!panelayout::RectOf(m, bb)) continue;
        if (!any) {
            l = bb.left;
            t = bb.top;
            r = bb.right;
            b = bb.bottom;
            any = true;
        } else {
            l = std::min(l, bb.left);
            t = std::min(t, bb.top);
            r = std::max(r, bb.right);
            b = std::max(b, bb.bottom);
        }
    }
    if (!any) {
        l = -200.0;
        t = -150.0;
        r = 200.0;
        b = 150.0;
    }
    l -= panelayout::kMargin;
    t -= panelayout::kMargin;
    r += panelayout::kMargin;
    b += panelayout::kMargin;
    const double cw = g_canvasRect.right - g_canvasRect.left;
    const double ch = g_canvasRect.bottom - g_canvasRect.top;
    const double bw = std::max(1.0, r - l), bh = std::max(1.0, b - t);
    double sc = std::min((cw - S(24)) / bw, (ch - S(24)) / bh);
    sc = std::clamp(sc, 0.02, 2.0);
    g_scale = sc;
    g_ox = g_canvasRect.left + cw / 2.0 - (l + r) / 2.0 * sc;
    g_oy = g_canvasRect.top + ch / 2.0 - (t + b) / 2.0 * sc;
}

void LayoutWindow() {
    const int pad = S(16);
    const int headerH = S(72);
    const int barH = S(56);
    g_listRect = {pad, headerH, pad + S(220), g_H - barH};
    g_setRect = {g_W - pad - S(250), headerH, g_W - pad, g_H - barH};
    g_canvasRect = {g_listRect.right + S(14), headerH, g_setRect.left - S(14), g_H - barH};
    g_typeRects.clear();
    const int itemH = S(146);
    int y = g_listRect.top + S(8);
    for (int t = 0; t < panelayout::kTypeCount; ++t) {
        g_typeRects.push_back({g_listRect.left + S(8), y, g_listRect.right - S(8), y + itemH});
        y += itemH + S(8);
    }
    g_btnSave = {g_setRect.left + S(8), g_H - S(14) - S(34), g_setRect.right - S(8), g_H - S(14)};
    g_btnPreset = {S(205), S(10), S(205) + S(180), S(10) + S(30)};
}

void HandleRects(const RECT& r, RECT out[4]) {
    const int side = S(10);
    const int h = side / 2;
    out[0] = RECT{r.left - h, r.top - h, r.left - h + side, r.top - h + side};
    out[1] = RECT{r.right - h, r.top - h, r.right - h + side, r.top - h + side};
    out[2] = RECT{r.right - h, r.bottom - h, r.right - h + side, r.bottom - h + side};
    out[3] = RECT{r.left - h, r.bottom - h, r.left - h + side, r.bottom - h + side};
}

EHit HitTest(POINT pt) {
    if (PtInRect(&g_btnPreset, pt)) return {kPreset, 0};
    if (PtInRect(&g_btnSave, pt)) return {kSave, 0};
    for (int i = 0; i < (int)g_typeRects.size(); ++i)
        if (PtInRect(&g_typeRects[i], pt)) return {kList, i};
    {
        const PaneGeom pg = PaneRects();
        for (int i = 0; i < (int)pg.variants.size(); ++i)
            if (PtInRect(&pg.variants[i], pt)) return {kVariant, i};
        if (PtInRect(&pg.lockBox, pt)) return {kLock, 0};
    }
    if (!PtInRect(&g_canvasRect, pt)) return {};
    if (g_sel >= 0 && g_sel < (int)g_work.size()) {
        RECT hs[4];
        HandleRects(ViewRect(g_work[g_sel]), hs);
        for (int i = 0; i < 4; ++i)
            if (PtInRect(&hs[i], pt)) return {kHandle, i};
    }
    for (int i = (int)g_work.size() - 1; i >= 0; --i) {
        RECT r = ViewRect(g_work[i]);
        if (PtInRect(&r, pt)) return {kModule, i};
    }
    return {};
}

// ---------------------------------------------------------------- 绘制
void DrawButton(HDC dc, const RECT& rc, const std::wstring& text, bool active, bool hover,
                bool disabled = false) {
    if (disabled) {
        FillRectC(dc, rc, theme::Bg);
        FrameRectC(dc, rc, theme::Mix(theme::Border, theme::Bg, 0.45), 1);
        DrawTextC(dc, text, rc, g_fonts.body, theme::Mix(theme::Bg, theme::Text, 0.35),
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        return;
    }
    COLORREF fill = active ? theme::Hot : theme::Bg;
    if (hover) fill = theme::Mix(fill, active ? theme::OnFill(theme::Hot) : theme::Text, 0.14);
    FillRectC(dc, rc, fill);
    FrameRectC(dc, rc, active ? theme::OnFill(theme::Hot) : theme::Border, 1);
    DrawTextC(dc, text, rc, g_fonts.body, active ? theme::OnFill(theme::Hot) : theme::Text,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

void DrawSmall(HDC dc, int x, int y, const std::wstring& s, COLORREF c = theme::TextDim) {
    RECT r = {x, y, x + S(240), y + S(20)};
    DrawTextLeft(dc, s, r, g_fonts.tiny, c);
}

void FillRed(HDC dc, const RECT& r) {
    if (r.right <= r.left || r.bottom <= r.top) return;
    // 1x1 源位图 + 常量透明度，半透明红色覆盖重叠区域
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 1;
    bi.bmiHeader.biHeight = -1;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = mem ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!mem || !bmp) {
        if (mem) DeleteDC(mem);
        return;
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    if (bits) *(uint32_t*)bits = 0x00FF3030u;
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 130, 0};
    AlphaBlend(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, mem, 0, 0, 1, 1, bf);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void PaintList(HDC dc) {
    const uint32_t day = ui::CurrentDayKey();
    for (int t = 0; t < panelayout::kTypeCount && t < (int)g_typeRects.size(); ++t) {
        const RECT& item = g_typeRects[t];
        const bool hover = (g_hover.kind == kList && g_hover.idx == t);
        FillRectC(dc, item, hover ? theme::Mix(theme::PanelBg, theme::Text, 0.05) : theme::PanelBg);
        FrameRectC(dc, item, theme::Border, 1);

        RECT pv = {item.left + S(8), item.top + S(8), item.right - S(8), item.bottom - S(30)};
        double bw = 0.0, bh = 0.0;
        panelayout::BaseSize(t, bw, bh);
        const double sc = std::min((double)(pv.right - pv.left) / bw,
                                   (double)(pv.bottom - pv.top) / bh);
        const int w = (int)lround(bw * sc), h = (int)lround(bh * sc);
        RECT pr = {pv.left + (pv.right - pv.left - w) / 2, pv.top + (pv.bottom - pv.top - h) / 2, 0, 0};
        pr.right = pr.left + w;
        pr.bottom = pr.top + h;
        DrawPreview(dc, pr, t, panelayout::DefaultVariant(t), day);

        RECT nr = {item.left, item.bottom - S(28), item.right, item.bottom - S(4)};
        DrawTextC(dc, panelayout::TypeName(t), nr, g_fonts.tiny, theme::Text,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
}

void PaintCanvas(HDC dc) {
    FillRectC(dc, g_canvasRect, theme::Bg);
    const uint32_t day = ui::CurrentDayKey();
    const int save = SaveDC(dc);
    IntersectClipRect(dc, g_canvasRect.left, g_canvasRect.top, g_canvasRect.right, g_canvasRect.bottom);

    // 中心原点十字线
    {
        const COLORREF lc = theme::Mix(theme::Bg, theme::Border, 0.35);
        const int x0 = VX(0.0), y0 = VY(0.0);
        if (x0 > g_canvasRect.left && x0 < g_canvasRect.right)
            VLineC(dc, g_canvasRect.top, g_canvasRect.bottom, x0, lc);
        if (y0 > g_canvasRect.top && y0 < g_canvasRect.bottom)
            HLineC(dc, g_canvasRect.left, g_canvasRect.right, y0, lc);
    }

    // 元素
    for (int i = 0; i < (int)g_work.size(); ++i) {
        const auto& m = g_work[i];
        RECT r = ViewRect(m);
        if (g_drag == kDragResize && i == g_sel && g_dragPrevDc) {
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            StretchBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top,
                       g_dragPrevDc, 0, 0, g_dragPrevW, g_dragPrevH, SRCCOPY);
        } else {
            DrawPreview(dc, r, m.type, m.variant, day);
        }
    }

    // 重叠区域：红色半透明
    for (int i = 0; i < (int)g_work.size(); ++i) {
        panelayout::Box a;
        if (!panelayout::FrameOf(g_work[i], a)) continue;
        for (int j = i + 1; j < (int)g_work.size(); ++j) {
            panelayout::Box b;
            if (!panelayout::FrameOf(g_work[j], b)) continue;
            const double l = std::max(a.left, b.left), t = std::max(a.top, b.top);
            const double r = std::min(a.right, b.right), btm = std::min(a.bottom, b.bottom);
            if (l < r && t < btm) {
                RECT rr = {VX(l), VY(t), VX(r), VY(btm)};
                FillRed(dc, rr);
                FrameRectC(dc, rr, RGB(255, 80, 80), 1);
            }
        }
    }

    // 选中框与角点
    if (g_sel >= 0 && g_sel < (int)g_work.size()) {
        const RECT r = ViewRect(g_work[g_sel]);
        FrameRectC(dc, r, theme::Hot, 2);
        RECT hs[4];
        HandleRects(r, hs);
        for (const RECT& h : hs) {
            FillRectC(dc, h, theme::Hot);
            FrameRectC(dc, h, theme::OnFill(theme::Hot), 1);
        }
    }

    // 吸附参考线
    if (g_guideX) {
        const int x = VX(g_guideXv);
        VLineC(dc, g_canvasRect.top, g_canvasRect.bottom, x, theme::Hot);
    }
    if (g_guideY) {
        const int y = VY(g_guideYv);
        HLineC(dc, g_canvasRect.left, g_canvasRect.right, y, theme::Hot);
    }

    // 从列表拖出的预览
    if (g_drag == kDragNew && g_ghostValid) {
        const RECT r = ViewRect(g_ghost);
        DrawPreview(dc, r, g_ghost.type, g_ghost.variant, day);
        FrameRectC(dc, r, theme::Hot, 2);
    }

    // 拖回列表时的删除提示
    if ((g_drag == kDragMove || g_drag == kDragNew) && g_overList)
        FrameRectC(dc, g_listRect, RGB(255, 80, 80), 2);

    RestoreDC(dc, save);
    FrameRectC(dc, g_canvasRect, theme::Border, 1);
}

void PaintSettings(HDC dc) {
    const PaneGeom pg = PaneRects();
    DrawSmall(dc, g_setRect.left + S(10), g_setRect.top - S(24), L"元素设置", theme::Text);
    if (g_sel < 0 || g_sel >= (int)g_work.size()) {
        DrawSmall(dc, g_setRect.left + S(12), pg.titleY, L"点击布局空间里的元素", theme::TextFaint);
        return;
    }
    const auto& m = g_work[g_sel];
    DrawSmall(dc, g_setRect.left + S(12), pg.titleY, panelayout::TypeName(m.type), theme::Text);

    DrawSmall(dc, g_setRect.left + S(12), pg.varLabelY, L"变种", theme::TextDim);
    const int vc = panelayout::VariantCount(m.type);
    for (int i = 0; i < vc && i < (int)pg.variants.size(); ++i) {
        const bool hover = (g_hover.kind == kVariant && g_hover.idx == i);
        DrawButton(dc, pg.variants[i], panelayout::VariantName(m.type, i), m.variant == i, hover);
    }
    if (vc == 0) DrawSmall(dc, g_setRect.left + S(12), pg.varLabelY + S(22), L"无变种", theme::TextFaint);

    DrawSmall(dc, g_setRect.left + S(12), pg.scaleLabelY, L"缩放", theme::TextDim);
    if (pg.showY) {
        const int fh = pg.xField.bottom - pg.xField.top;
        RECT xl = {pg.xLabel.left, pg.xLabel.top, pg.xLabel.right, pg.xLabel.top + fh};
        RECT yl = {pg.yLabel.left, pg.yLabel.top, pg.yLabel.right, pg.yLabel.top + fh};
        DrawTextC(dc, L"X", xl, g_fonts.body, theme::Text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        DrawTextC(dc, L"Y", yl, g_fonts.body, theme::Text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        RECT xp = {pg.xField.right + S(3), pg.xField.top, pg.xField.right + S(15), pg.xField.top + fh};
        RECT yp = {pg.yField.right + S(3), pg.yField.top, pg.yField.right + S(15), pg.yField.top + fh};
        DrawTextC(dc, L"%", xp, g_fonts.tiny, theme::TextDim);
        DrawTextC(dc, L"%", yp, g_fonts.tiny, theme::TextDim);
    } else {
        RECT xp = {pg.xField.right + S(3), pg.xField.top, pg.xField.right + S(15), pg.xField.bottom};
        DrawTextC(dc, L"%", xp, g_fonts.tiny, theme::TextDim);
    }

    if (m.type != panelayout::kKeyboard) {
        const bool on = m.lock;
        FillRectC(dc, pg.lockBox, on ? theme::Hot : theme::Bg);
        FrameRectC(dc, pg.lockBox, on ? theme::OnFill(theme::Hot) : theme::Border, 1);
        RECT lr = {pg.lockBox.right + S(8), pg.lockY, g_setRect.right - S(12), pg.lockY + S(26)};
        DrawTextLeft(dc, L"锁定比例", lr, g_fonts.body, theme::Text);
    }
}

void PaintAll(HDC dc) {
    FillRectC(dc, {0, 0, g_W, g_H}, theme::Primary);
    DrawTextLeft(dc, L"布局管理器", {S(22), S(12), g_W - S(22), S(44)}, g_fonts.title, theme::Text);

    PaintList(dc);
    PaintCanvas(dc);
    PaintSettings(dc);

    DrawButton(dc, g_btnPreset, L"布局预设", false, g_hover.kind == kPreset);
    DrawButton(dc, g_btnSave, L"保存", true, g_hover.kind == kSave);
}

// ---------------------------------------------------------------- 操作
void RestoreOwner() {
    if (g_owner && IsWindow(g_owner)) EnableWindow(g_owner, TRUE);
}

void TrySave() {
    if (g_work.empty()) {
        MessageBoxW(g_hwnd, L"布局不能为空", L"布局管理器", MB_OK | MB_ICONWARNING);
        return;
    }
    if (panelayout::AnyOverlap(g_work)) {
        MessageBoxW(g_hwnd, L"存在重叠或间距不足的元素，请调整后再保存", L"布局管理器",
                    MB_OK | MB_ICONWARNING);
        return;
    }
    panelayout::Items() = g_work;
    panelayout::Save();
    ui::Relayout();
    RestoreOwner();
    DestroyWindow(g_hwnd);
}

void UpdateGhost(POINT pt) {
    g_ghostValid = false;
    g_guideX = g_guideY = false;
    if (!PtInRect(&g_canvasRect, pt)) return;
    panelayout::Module m;
    m.type = g_dragType;
    m.variant = panelayout::DefaultVariant(g_dragType);
    double bw = 0.0, bh = 0.0;
    panelayout::BaseSize(m.type, bw, bh);
    m.x = LX(pt.x) - bw / 2.0;
    m.y = LY(pt.y) - bh / 2.0;
    std::vector<double> tx, ty;
    CollectTargets(-1, tx, ty);
    const double th = S(8) / g_scale;
    double d = 0.0, gv = 0.0;
    panelayout::Box fb;
    if (panelayout::FrameOf(m, fb)) {
        if (SnapEdges(fb.left, fb.right, tx, th, d, gv)) {
            m.x += d;
            g_guideX = true;
            g_guideXv = gv;
        }
        if (SnapEdges(fb.top, fb.bottom, ty, th, d, gv)) {
            m.y += d;
            g_guideY = true;
            g_guideYv = gv;
        }
    }
    g_ghost = m;
    g_ghostValid = true;
}

void UpdateMove(POINT pt) {
    if (g_sel < 0 || g_sel >= (int)g_work.size()) return;
    panelayout::Module m = g_dragOrig;
    m.x = g_dragOrig.x + (pt.x - g_dragStart.x) / g_scale;
    m.y = g_dragOrig.y + (pt.y - g_dragStart.y) / g_scale;
    panelayout::Box b;
    if (panelayout::FrameOf(m, b)) {
        std::vector<double> tx, ty;
        CollectTargets(g_sel, tx, ty);
        const double th = S(8) / g_scale;
        double d = 0.0, gv = 0.0;
        g_guideX = g_guideY = false;
        if (SnapEdges(b.left, b.right, tx, th, d, gv)) {
            m.x += d;
            g_guideX = true;
            g_guideXv = gv;
        }
        if (SnapEdges(b.top, b.bottom, ty, th, d, gv)) {
            m.y += d;
            g_guideY = true;
            g_guideYv = gv;
        }
    }
    g_work[g_sel] = m;
}

void UpdateResize(POINT pt) {
    if (g_sel < 0 || g_sel >= (int)g_work.size()) return;
    double px = LX(pt.x), py = LY(pt.y);
    std::vector<double> tx, ty;
    CollectTargets(g_sel, tx, ty);
    const double th = S(8) / g_scale;
    const bool leftSide = (g_dragCorner == 0 || g_dragCorner == 3);
    const bool topSide = (g_dragCorner == 0 || g_dragCorner == 1);
    g_guideX = g_guideY = false;
    // 光标在可见边上，参与吸附的是外框边（左右/上下各偏移 5px）
    {
        double best = th, d = 0.0, gv = 0.0;
        bool found = false;
        for (double t : tx) {
            const double cand = leftSide ? t + panelayout::kFrame : t - panelayout::kFrame;
            const double dd = cand - px;
            if (std::fabs(dd) < best) {
                best = std::fabs(dd);
                d = dd;
                gv = t;
                found = true;
            }
        }
        if (found) {
            px += d;
            g_guideX = true;
            g_guideXv = gv;
        }
    }
    {
        double best = th, d = 0.0, gv = 0.0;
        bool found = false;
        for (double t : ty) {
            const double cand = topSide ? t + panelayout::kFrame : t - panelayout::kFrame;
            const double dd = cand - py;
            if (std::fabs(dd) < best) {
                best = std::fabs(dd);
                d = dd;
                gv = t;
                found = true;
            }
        }
        if (found) {
            py += d;
            g_guideY = true;
            g_guideYv = gv;
        }
    }
    panelayout::Module out;
    ResizeFrom(g_dragOrig, g_dragCorner, px, py, out);
    g_work[g_sel] = out;
    SyncEdits();
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = hwnd;
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
            COLORREF bc = theme::Primary;
            DwmSetWindowAttribute(hwnd, 34, &bc, sizeof(bc));
            COLORREF capc = theme::Bg;
            DwmSetWindowAttribute(hwnd, 35, &capc, sizeof(capc));
            COLORREF txtc = theme::Text;
            DwmSetWindowAttribute(hwnd, 36, &txtc, sizeof(txtc));
            g_dpi = DpiOf(hwnd);
            g_s = g_dpi / 96.0;
            g_W = S(1180);
            g_H = S(760);
            RECT rc = {0, 0, g_W, g_H};
            AdjustWindowRectExForDpi(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0, g_dpi);
            SetWindowPos(hwnd, HWND_TOP, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                         SWP_NOMOVE | SWP_NOACTIVATE);
            CreateFonts(g_fonts, g_dpi);
            g_work = panelayout::Items();
            g_sel = -1;
            LayoutWindow();
            FitView();
            g_editBrush = CreateSolidBrush(theme::PanelBg);
            g_edPctX = CreateWindowExW(0, L"EDIT", L"",
                                       WS_CHILD | ES_AUTOHSCROLL | ES_NUMBER | ES_CENTER, 0, 0, 10, 10,
                                       hwnd, (HMENU)(INT_PTR)kPctEditX, g_inst, nullptr);
            g_edPctY = CreateWindowExW(0, L"EDIT", L"",
                                       WS_CHILD | ES_AUTOHSCROLL | ES_NUMBER | ES_CENTER, 0, 0, 10, 10,
                                       hwnd, (HMENU)(INT_PTR)kPctEditY, g_inst, nullptr);
            if (g_edPctX) SendMessageW(g_edPctX, WM_SETFONT, (WPARAM)g_fonts.body, TRUE);
            if (g_edPctY) SendMessageW(g_edPctY, WM_SETFONT, (WPARAM)g_fonts.body, TRUE);
            SyncEdits();
            cursorheat::SetFrozen(true);
            return 0;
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
        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wParam;
            SetBkColor(dc, theme::PanelBg);
            SetTextColor(dc, theme::Text);
            return (LRESULT)g_editBrush;
        }
        case WM_COMMAND: {
            const int id = LOWORD(wParam);
            const int code = HIWORD(wParam);
            if (id == kPctEditX || id == kPctEditY) {
                if (g_syncingEdits) return 0;
                const bool isY = (id == kPctEditY);
                if (code == EN_CHANGE) ApplyEditPercent(isY);
                else if (code == EN_KILLFOCUS) CommitEdit(isY);
                return 0;
            }
            break;
        }
        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (g_drag == kDragNew) {
                g_overList = PtInRect(&g_listRect, pt) != FALSE;
                UpdateGhost(pt);
                InvalidateRect(hwnd, &g_canvasRect, FALSE);
                if (g_overList) InvalidateRect(hwnd, &g_listRect, FALSE);
                return 0;
            }
            if (g_drag == kDragMove) {
                g_overList = PtInRect(&g_listRect, pt) != FALSE;
                UpdateMove(pt);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (g_drag == kDragResize) {
                UpdateResize(pt);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (g_drag == kDragPan) {
                g_ox = g_panOx + (pt.x - g_dragStart.x);
                g_oy = g_panOy + (pt.y - g_dragStart.y);
                InvalidateRect(hwnd, &g_canvasRect, FALSE);
                return 0;
            }
            const EHit h = HitTest(pt);
            if (h.kind != g_hover.kind || h.idx != g_hover.idx) {
                g_hover = h;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            LPCTSTR cur = IDC_ARROW;
            if (h.kind == kHandle) cur = (h.idx == 0 || h.idx == 2) ? IDC_SIZENWSE : IDC_SIZENESW;
            else if (h.kind == kModule) cur = IDC_SIZEALL;
            else if (h.kind != kNone) cur = IDC_HAND;
            SetCursor(LoadCursorW(nullptr, cur));
            return 0;
        }
        case WM_LBUTTONDOWN: {
            SetFocus(hwnd);
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const EHit h = HitTest(pt);
            if (h.kind == kPreset) {
                OpenPresets();
                return 0;
            }
            if (h.kind == kSave) {
                TrySave();
                return 0;
            }
            if (h.kind == kList) {
                g_drag = kDragNew;
                g_dragType = h.idx;
                g_dragStart = pt;
                g_sel = -1;
                g_ghostValid = false;
                SyncEdits();
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (h.kind == kVariant) {
                if (g_sel >= 0 && g_sel < (int)g_work.size()) {
                    g_work[g_sel].variant = h.idx;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (h.kind == kLock) {
                if (g_sel >= 0 && g_sel < (int)g_work.size()) {
                    g_work[g_sel].lock = !g_work[g_sel].lock;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (h.kind == kHandle && g_sel >= 0 && g_sel < (int)g_work.size()) {
                g_drag = kDragResize;
                g_dragCorner = h.idx;
                g_dragStart = pt;
                g_dragOrig = g_work[g_sel];
                RECT vr = ViewRect(g_work[g_sel]);
                MakeDragPreview(g_work[g_sel].type, g_work[g_sel].variant,
                                vr.right - vr.left, vr.bottom - vr.top, ui::CurrentDayKey());
                SetCapture(hwnd);
                return 0;
            }
            if (h.kind == kModule) {
                g_sel = h.idx;
                g_drag = kDragMove;
                g_dragStart = pt;
                g_dragOrig = g_work[g_sel];
                g_overList = false;
                SyncEdits();
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (PtInRect(&g_canvasRect, pt)) {
                g_sel = -1;
                g_drag = kDragPan;
                g_dragStart = pt;
                g_panOx = g_ox;
                g_panOy = g_oy;
                SyncEdits();
                SetCapture(hwnd);
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MBUTTONDOWN: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_canvasRect, pt) && g_drag == kDragNone) {
                g_drag = kDragPan;
                g_dragStart = pt;
                g_panOx = g_ox;
                g_panOy = g_oy;
                SetCapture(hwnd);
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            }
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_MBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (g_drag == kDragNew) {
                ReleaseCapture();
                if (g_ghostValid && !g_overList && PtInRect(&g_canvasRect, pt)) {
                    g_work.push_back(g_ghost);
                    g_sel = (int)g_work.size() - 1;
                    SyncEdits();
                }
            } else if (g_drag == kDragMove) {
                ReleaseCapture();
                if (g_overList) {
                    if (g_sel >= 0 && g_sel < (int)g_work.size()) {
                        g_work.erase(g_work.begin() + g_sel);
                    }
                    g_sel = -1;
                    SyncEdits();
                } else if (!PtInRect(&g_canvasRect, pt)) {
                    if (g_sel >= 0 && g_sel < (int)g_work.size()) g_work[g_sel] = g_dragOrig;
                }
            } else if (g_drag == kDragResize || g_drag == kDragPan) {
                ReleaseCapture();
            }
            ClearDragPreview();
            g_drag = kDragNone;
            g_ghostValid = false;
            g_overList = false;
            g_guideX = g_guideY = false;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &pt);
            if (!PtInRect(&g_canvasRect, pt)) return 0;
            const double delta = GET_WHEEL_DELTA_WPARAM(wParam);
            const double f = delta > 0 ? 1.1 : 1.0 / 1.1;
            const double lx = LX(pt.x), ly = LY(pt.y);
            g_scale = std::clamp(g_scale * f, 0.01, 4.0);
            g_ox = pt.x - lx * g_scale;
            g_oy = pt.y - ly * g_scale;
            InvalidateRect(hwnd, &g_canvasRect, FALSE);
            return 0;
        }
        case WM_CLOSE:
            RestoreOwner();
            DestroyWindow(g_hwnd);
            return 0;
        case WM_DESTROY:
            if (g_ph) DestroyWindow(g_ph);
            ClearDragPreview();
            ClearPreviews();
            cursorheat::SetFrozen(false);
            DestroyFonts(g_fonts);
            if (g_editBrush) {
                DeleteObject(g_editBrush);
                g_editBrush = nullptr;
            }
            if (g_owner) EnableWindow(g_owner, TRUE);
            g_edPctX = g_edPctY = nullptr;
            g_hwnd = nullptr;
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}


// ---------------------------------------------------------------- 布局预设窗口
constexpr const wchar_t* kPresetClass = L"MKStat_Preset";

struct PresetGeom {
    RECT list = {0, 0, 0, 0}, name = {0, 0, 0, 0}, newBtn = {0, 0, 0, 0};
    RECT useBtn = {0, 0, 0, 0}, saveBtn = {0, 0, 0, 0}, delBtn = {0, 0, 0, 0}, closeBtn = {0, 0, 0, 0};
    int rowH = 0;
    int visibleRows = 0;
};

PresetGeom PresetLayout() {
    PresetGeom g;
    const int W = S(360), H = S(330);
    g.rowH = S(30);
    g.list = RECT{S(12), S(12), W - S(12), H - S(108)};
    g.visibleRows = std::max(1, (int)(g.list.bottom - g.list.top - 2) / g.rowH);
    g.name = RECT{S(12), H - S(98), W - S(12) - S(84), H - S(98) + S(26)};
    g.newBtn = RECT{W - S(12) - S(76), H - S(98), W - S(12), H - S(98) + S(26)};
    const int by = H - S(54), bh = S(32);
    const int bw = (W - S(24) - 3 * S(8)) / 4;
    int x = S(12);
    g.useBtn = RECT{x, by, x + bw, by + bh};
    x += bw + S(8);
    g.saveBtn = RECT{x, by, x + bw, by + bh};
    x += bw + S(8);
    g.delBtn = RECT{x, by, x + bw, by + bh};
    x += bw + S(8);
    g.closeBtn = RECT{x, by, x + bw, by + bh};
    return g;
}

int g_pSel = -1;
int g_pScroll = 0;
HWND g_pEdit = nullptr;
HBRUSH g_pBrush = nullptr;
EHit g_pHover;

int PresetCount() { return (int)panelayout::Presets().size(); }

// 选中的是内置默认预设（默认布局 / 双光标布局）时，保存当前与清除禁用
bool PresetLocked() {
    return g_pSel >= 0 && g_pSel < PresetCount() &&
           panelayout::IsDefaultPresetName(panelayout::Presets()[g_pSel].name);
}

std::wstring TrimName(const std::wstring& s) {
    const size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return L"";
    const size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}

void PresetEnsureVisible() {
    const PresetGeom pg = PresetLayout();
    if (g_pSel < 0) return;
    if (g_pSel < g_pScroll) g_pScroll = g_pSel;
    if (g_pSel >= g_pScroll + pg.visibleRows) g_pScroll = g_pSel - pg.visibleRows + 1;
    g_pScroll = std::max(0, g_pScroll);
}

void PresetNew() {
    if (!g_pEdit) return;
    wchar_t buf[64] = {};
    GetWindowTextW(g_pEdit, buf, 64);
    const std::wstring name = TrimName(buf);
    if (name.empty()) {
        MessageBoxW(g_ph, L"请输入预设名称", L"布局预设", MB_OK | MB_ICONWARNING);
        return;
    }
    for (const auto& p : panelayout::Presets()) {
        if (p.name == name) {
            MessageBoxW(g_ph, L"名称已存在", L"布局预设", MB_OK | MB_ICONWARNING);
            return;
        }
    }
    panelayout::Presets().push_back(panelayout::Preset{name, g_work});
    panelayout::SavePresets();
    g_pSel = PresetCount() - 1;
    PresetEnsureVisible();
    SetWindowTextW(g_pEdit, L"新预设");
    InvalidateRect(g_ph, nullptr, FALSE);
}

void PresetUse() {
    if (g_pSel < 0 || g_pSel >= PresetCount()) return;
    g_work = panelayout::Presets()[g_pSel].items;
    g_sel = -1;
    FitView();
    SyncEdits();
    InvalidateRect(g_hwnd, nullptr, FALSE);
    DestroyWindow(g_ph);
}

void PresetOverwrite() {
    if (g_pSel < 0 || g_pSel >= PresetCount()) return;
    auto& p = panelayout::Presets()[g_pSel];
    if (panelayout::IsDefaultPresetName(p.name)) return;   // 默认预设不可修改
    const std::wstring msg = L"用当前布局覆盖预设「" + p.name + L"」？";
    if (MessageBoxW(g_ph, msg.c_str(), L"布局预设", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    p.items = g_work;
    panelayout::SavePresets();
}

void PresetDelete() {
    if (g_pSel < 0 || g_pSel >= PresetCount()) return;
    const std::wstring name = panelayout::Presets()[g_pSel].name;
    if (panelayout::IsDefaultPresetName(name)) return;   // 默认预设不可清除
    const std::wstring msg = L"删除预设「" + name + L"」？";
    if (MessageBoxW(g_ph, msg.c_str(), L"布局预设", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    panelayout::Presets().erase(panelayout::Presets().begin() + g_pSel);
    panelayout::SavePresets();
    if (g_pSel >= PresetCount()) g_pSel = PresetCount() - 1;
    PresetEnsureVisible();
    InvalidateRect(g_ph, nullptr, FALSE);
}

void PaintPresets(HDC dc) {
    FillRectC(dc, {0, 0, S(360), S(330)}, theme::Primary);
    const PresetGeom pg = PresetLayout();
    FillRectC(dc, pg.list, theme::Bg);
    FrameRectC(dc, pg.list, theme::Border, 1);
    const int n = PresetCount();
    for (int i = 0; i < pg.visibleRows; ++i) {
        const int idx = g_pScroll + i;
        if (idx >= n) break;
        RECT r = {pg.list.left + 1, pg.list.top + 1 + i * pg.rowH, pg.list.right - 1,
                  pg.list.top + 1 + (i + 1) * pg.rowH};
        const bool sel = (idx == g_pSel);
        const bool hov = (g_pHover.kind == 1 && g_pHover.idx == idx);
        const COLORREF fill =
            sel ? theme::Hot : (hov ? theme::Mix(theme::Bg, theme::Text, 0.08) : theme::Bg);
        FillRectC(dc, r, fill);
        RECT tr = {r.left + S(8), r.top, r.right - S(8), r.bottom};
        DrawTextLeft(dc, panelayout::Presets()[idx].name, tr, g_fonts.body,
                     sel ? theme::OnFill(theme::Hot) : theme::Text);
    }
    if (n == 0) DrawTextC(dc, L"无预设", pg.list, g_fonts.body, theme::TextFaint);
    {
        RECT fr = pg.name;
        InflateRect(&fr, 1, 1);
        FrameRectC(dc, fr, theme::Border, 1);
    }
    DrawButton(dc, pg.newBtn, L"新建", false, g_pHover.kind == 2);
    DrawButton(dc, pg.useBtn, L"使用", true, g_pHover.kind == 3);
    const bool locked = PresetLocked();
    DrawButton(dc, pg.saveBtn, L"保存当前", false, !locked && g_pHover.kind == 4, locked);
    DrawButton(dc, pg.delBtn, L"清除", false, !locked && g_pHover.kind == 5, locked);
    DrawButton(dc, pg.closeBtn, L"关闭", false, g_pHover.kind == 6);
}

EHit PresetHit(POINT pt) {
    const PresetGeom pg = PresetLayout();
    if (PtInRect(&pg.newBtn, pt)) return {2, 0};
    if (PtInRect(&pg.useBtn, pt)) return {3, 0};
    if (PtInRect(&pg.saveBtn, pt)) return {4, 0};
    if (PtInRect(&pg.delBtn, pt)) return {5, 0};
    if (PtInRect(&pg.closeBtn, pt)) return {6, 0};
    if (PtInRect(&pg.list, pt)) {
        const int i = (pt.y - (pg.list.top + 1)) / pg.rowH;
        const int idx = g_pScroll + i;
        if (idx >= 0 && idx < PresetCount()) return {1, idx};
    }
    return {};
}

LRESULT CALLBACK PresetWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_ph = hwnd;
            g_pHover = EHit{};
            g_pScroll = 0;
            g_pSel = PresetCount() > 0 ? 0 : -1;
            g_pBrush = CreateSolidBrush(theme::Bg);
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
            COLORREF bc = theme::Primary;
            DwmSetWindowAttribute(hwnd, 34, &bc, sizeof(bc));
            COLORREF capc = theme::Bg;
            DwmSetWindowAttribute(hwnd, 35, &capc, sizeof(capc));
            COLORREF txtc = theme::Text;
            DwmSetWindowAttribute(hwnd, 36, &txtc, sizeof(txtc));
            RECT rc = {0, 0, S(360), S(330)};
            const DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
            const DWORD ex = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            AdjustWindowRectExForDpi(&rc, style, FALSE, ex, g_dpi);
            SetWindowPos(hwnd, HWND_TOP, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                         SWP_NOMOVE | SWP_NOACTIVATE);
            const PresetGeom pg = PresetLayout();
            g_pEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                      pg.name.left, pg.name.top, pg.name.right - pg.name.left,
                                      pg.name.bottom - pg.name.top, hwnd, (HMENU)(INT_PTR)2001,
                                      g_inst, nullptr);
            if (g_pEdit) {
                SendMessageW(g_pEdit, WM_SETFONT, (WPARAM)g_fonts.body, TRUE);
                SetWindowTextW(g_pEdit, L"新预设");
                SetFocus(g_pEdit);
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            BackBuffer bb;
            if (bb.Begin(hwnd)) {
                PaintPresets(bb.dc);
                BitBlt(dc, 0, 0, bb.w, bb.h, bb.dc, 0, 0, SRCCOPY);
                bb.End();
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wParam;
            SetBkColor(dc, theme::Bg);
            SetTextColor(dc, theme::Text);
            return (LRESULT)g_pBrush;
        }
        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const EHit h = PresetHit(pt);
            if (h.kind != g_pHover.kind || h.idx != g_pHover.idx) {
                g_pHover = h;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            const bool clickable =
                h.kind && !((h.kind == 4 || h.kind == 5) && PresetLocked());
            SetCursor(LoadCursorW(nullptr, clickable ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const EHit h = PresetHit(pt);
            switch (h.kind) {
                case 1:
                    g_pSel = h.idx;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                case 2: PresetNew(); return 0;
                case 3: PresetUse(); return 0;
                case 4: if (!PresetLocked()) PresetOverwrite(); return 0;
                case 5: if (!PresetLocked()) PresetDelete(); return 0;
                case 6: DestroyWindow(hwnd); return 0;
                default: break;
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            const PresetGeom pg = PresetLayout();
            const int maxScroll = std::max(0, PresetCount() - pg.visibleRows);
            g_pScroll = std::clamp(g_pScroll + (delta > 0 ? -1 : 1), 0, maxScroll);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (g_pBrush) {
                DeleteObject(g_pBrush);
                g_pBrush = nullptr;
            }
            g_pEdit = nullptr;
            g_ph = nullptr;
            if (g_hwnd) {
                EnableWindow(g_hwnd, TRUE);
                InvalidateRect(g_hwnd, nullptr, FALSE);
            }
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void OpenPresets() {
    if (g_ph) {
        SetForegroundWindow(g_ph);
        return;
    }
    panelayout::LoadPresets();
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    RECT rc = {0, 0, S(360), S(330)};
    AdjustWindowRectExForDpi(&rc, style, FALSE, 0, g_dpi);
    RECT er = {};
    if (g_hwnd) GetWindowRect(g_hwnd, &er);
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    const int x = er.left + ((er.right - er.left) - w) / 2;
    const int y = er.top + ((er.bottom - er.top) - h) / 2;
    g_ph = CreateWindowExW(0, kPresetClass, L"布局预设", style, x, y, w, h, g_hwnd,
                           nullptr, g_inst, nullptr);
    if (!g_ph) return;
    appicon::ApplyToWindow(g_ph);
    EnableWindow(g_hwnd, FALSE);
    ShowWindow(g_ph, SW_SHOW);
    SetForegroundWindow(g_ph);
}

} // namespace

void RegisterClass(HINSTANCE inst) {
    g_inst = inst;
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = kClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    RegisterClassExW(&wc);
    WNDCLASSEXW wc2 = {sizeof(wc2)};
    wc2.lpfnWndProc = PresetWndProc;
    wc2.hInstance = inst;
    wc2.lpszClassName = kPresetClass;
    wc2.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc2.hbrBackground = nullptr;
    RegisterClassExW(&wc2);
}

void Open(HWND owner) {
    if (g_hwnd) {
        SetForegroundWindow(g_hwnd);
        return;
    }
    g_owner = owner;
    g_hwnd = CreateWindowExW(0, kClass, L"布局管理器",
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT,
                             S(1180), S(760), owner, nullptr, g_inst, nullptr);
    if (!g_hwnd) return;
    appicon::ApplyToWindow(g_hwnd);
    RECT orc = {}, wr = {};
    GetWindowRect(owner, &orc);
    GetWindowRect(g_hwnd, &wr);
    const int w = wr.right - wr.left, h = wr.bottom - wr.top;
    const int x = orc.left + ((orc.right - orc.left) - w) / 2;
    const int y = orc.top + ((orc.bottom - orc.top) - h) / 2;
    SetWindowPos(g_hwnd, HWND_TOP, x, y, w, h, SWP_NOACTIVATE);
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    SetFocus(g_hwnd);
    EnableWindow(owner, FALSE);
}

} // namespace layoutui
