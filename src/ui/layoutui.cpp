#include "ui/layoutui.h"

#include "ui/panelayout.h"
#include "ui/ui.h"
#include "ui/theme.h"
#include "core/util.h"

#include <algorithm>
#include <cstdio>

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "msimg32.lib")

namespace layoutui {
namespace {

constexpr const wchar_t* kClass = L"MKStat_Layout";

HWND g_hwnd = nullptr;
HWND g_owner = nullptr;
HINSTANCE g_inst = nullptr;
int g_dpi = 96;
double g_s = 1.0;
int g_W = 0, g_H = 0;
Fonts g_fonts;

std::vector<panelayout::Module> g_work;
int g_sel = -1;

// 视图：布局坐标 → 窗口像素
double g_scale = 1.0;
double g_ox = 0.0, g_oy = 0.0;

RECT g_listRect = {}, g_canvasRect = {}, g_setRect = {};
RECT g_btnReset = {}, g_btnSave = {};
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
enum EKind { kNone = 0, kList = 1, kReset = 2, kSave = 3, kVariant = 4, kLock = 5, kModule = 6, kHandle = 7 };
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

// 选中元素的右侧设置区几何
struct PaneGeom {
    std::vector<RECT> variants;
    RECT lockBox = {0, 0, 0, 0};
    int titleY = 0;
    int varLabelY = 0;
    int scaleLabelY = 0;
    int scaleValueY = 0;
    int lockY = 0;
    int hintY = 0;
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
        g.lockY = g.scaleValueY + S(26);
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

void CollectTargets(int exclude, std::vector<double>& tx, std::vector<double>& ty) {
    tx.clear();
    ty.clear();
    tx.push_back(0.0);
    ty.push_back(0.0);
    for (int i = 0; i < (int)g_work.size(); ++i) {
        if (i == exclude) continue;
        panelayout::Box b;
        if (!panelayout::RectOf(g_work[i], b)) continue;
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

// 按角点拖动计算新尺寸；px/py 为鼠标在布局坐标中的位置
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
    g_btnReset = {g_listRect.left + S(8), g_H - S(14) - S(34), g_listRect.right - S(8), g_H - S(14)};
    g_btnSave = {g_setRect.left + S(8), g_H - S(14) - S(34), g_setRect.right - S(8), g_H - S(14)};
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
    if (PtInRect(&g_btnReset, pt)) return {kReset, 0};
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
void DrawButton(HDC dc, const RECT& rc, const std::wstring& text, bool active, bool hover) {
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
    DrawSmall(dc, g_listRect.left + S(6), g_listRect.top - S(24), L"元素", theme::Text);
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
        const int save = SaveDC(dc);
        IntersectClipRect(dc, pv.left, pv.top, pv.right, pv.bottom);
        ui::PaintModulePreview(dc, t, panelayout::DefaultVariant(t), pr, day);
        RestoreDC(dc, save);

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
    for (const auto& m : g_work) {
        RECT r = ViewRect(m);
        ui::PaintModulePreview(dc, m.type, m.variant, r, day);
    }

    // 重叠区域：红色半透明
    for (int i = 0; i < (int)g_work.size(); ++i) {
        panelayout::Box a;
        if (!panelayout::RectOf(g_work[i], a)) continue;
        for (int j = i + 1; j < (int)g_work.size(); ++j) {
            panelayout::Box b;
            if (!panelayout::RectOf(g_work[j], b)) continue;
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
        ui::PaintModulePreview(dc, g_ghost.type, g_ghost.variant, r, day);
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

    wchar_t buf[96];
    DrawSmall(dc, g_setRect.left + S(12), pg.scaleLabelY, L"缩放", theme::TextDim);
    if (m.type == panelayout::kKeyboard) {
        swprintf_s(buf, L"%.0f%%", m.sx * 100.0);
    } else {
        swprintf_s(buf, L"宽 %.0f%%    高 %.0f%%", m.sx * 100.0, m.sy * 100.0);
    }
    RECT vr = {g_setRect.left + S(12), pg.scaleValueY, g_setRect.right - S(12), pg.scaleValueY + S(22)};
    DrawTextLeft(dc, buf, vr, g_fonts.body, theme::Text);

    if (m.type != panelayout::kKeyboard) {
        const bool on = m.lock;
        FillRectC(dc, pg.lockBox, on ? theme::Hot : theme::Bg);
        FrameRectC(dc, pg.lockBox, on ? theme::OnFill(theme::Hot) : theme::Border, 1);
        RECT lr = {pg.lockBox.right + S(8), pg.lockY, g_setRect.right - S(12), pg.lockY + S(26)};
        DrawTextLeft(dc, L"锁定比例", lr, g_fonts.body, theme::Text);
    }
    DrawSmall(dc, g_setRect.left + S(12), pg.hintY, L"拖动角点缩放", theme::TextFaint);
    DrawSmall(dc, g_setRect.left + S(12), pg.hintY + S(20), L"拖到左侧列表可删除", theme::TextFaint);
}

void PaintAll(HDC dc) {
    FillRectC(dc, {0, 0, g_W, g_H}, theme::Primary);
    DrawTextLeft(dc, L"布局管理器", {S(22), S(12), g_W - S(22), S(44)}, g_fonts.title, theme::Text);
    DrawSmall(dc, S(22), S(46), L"拖动左侧元素到布局空间；滚轮缩放，中键拖动平移", theme::TextFaint);

    PaintList(dc);
    PaintCanvas(dc);
    PaintSettings(dc);

    DrawButton(dc, g_btnReset, L"恢复默认布局", false, g_hover.kind == kReset);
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
        MessageBoxW(g_hwnd, L"存在重叠的元素，请调整后再保存", L"布局管理器",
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
    if (SnapEdges(m.x, m.x + bw, tx, th, d, gv)) {
        m.x += d;
        g_guideX = true;
        g_guideXv = gv;
    }
    if (SnapEdges(m.y, m.y + bh, ty, th, d, gv)) {
        m.y += d;
        g_guideY = true;
        g_guideYv = gv;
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
    if (panelayout::RectOf(m, b)) {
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
    double d = 0.0, gv = 0.0;
    g_guideX = g_guideY = false;
    if (SnapEdges(px, px, tx, th, d, gv)) {
        px += d;
        g_guideX = true;
        g_guideXv = gv;
    }
    if (SnapEdges(py, py, ty, th, d, gv)) {
        py += d;
        g_guideY = true;
        g_guideYv = gv;
    }
    panelayout::Module out;
    ResizeFrom(g_dragOrig, g_dragCorner, px, py, out);
    g_work[g_sel] = out;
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
        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (g_drag == kDragNew) {
                g_overList = PtInRect(&g_listRect, pt) != FALSE;
                UpdateGhost(pt);
                InvalidateRect(hwnd, nullptr, FALSE);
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
                InvalidateRect(hwnd, nullptr, FALSE);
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
            if (h.kind == kReset) {
                g_work = panelayout::DefaultLayout();
                g_sel = -1;
                FitView();
                InvalidateRect(hwnd, nullptr, FALSE);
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
                SetCapture(hwnd);
                return 0;
            }
            if (h.kind == kModule) {
                g_sel = h.idx;
                g_drag = kDragMove;
                g_dragStart = pt;
                g_dragOrig = g_work[g_sel];
                g_overList = false;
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
                }
            } else if (g_drag == kDragMove) {
                ReleaseCapture();
                if (g_overList) {
                    if (g_sel >= 0 && g_sel < (int)g_work.size()) {
                        g_work.erase(g_work.begin() + g_sel);
                    }
                    g_sel = -1;
                } else if (!PtInRect(&g_canvasRect, pt)) {
                    if (g_sel >= 0 && g_sel < (int)g_work.size()) g_work[g_sel] = g_dragOrig;
                }
            } else if (g_drag == kDragResize || g_drag == kDragPan) {
                ReleaseCapture();
            }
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
            // 保持光标下的布局点在原位置
            g_ox = pt.x - lx * g_scale;
            g_oy = pt.y - ly * g_scale;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_CLOSE:
            RestoreOwner();
            DestroyWindow(g_hwnd);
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
    g_inst = inst;
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = kClass;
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
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kClass, L"布局管理器",
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT,
                             S(1180), S(760), owner, nullptr, g_inst, nullptr);
    if (!g_hwnd) return;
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
