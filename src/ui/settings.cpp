#include "ui/settings.h"

#include "app/app.h"
#include "core/config.h"
#include "input/input.h"
#include "ui/appearance.h"
#include "input/devices.h"
#include "ui/devpicker.h"
#include "ui/rulesui.h"
#include "store/store.h"
#include "ui/theme.h"
#include "ui/appicon.h"
#include "core/util.h"
#include "ui/layoutui.h"

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

namespace settings_ui {
namespace {

struct Field {
    HWND         edit = nullptr;
    RECT         rc = {};
    std::wstring label;
    int          value = 0;
    int          minV = 0;
    int          maxV = 999999;
    bool         decimal = false;   // 用小数（值存 ×100）显示/解析
};

HWND   g_hwnd = nullptr;
HWND   g_owner = nullptr;
// 关闭模态窗口时把激活状态还给 owner：
// 只 EnableWindow不会激活它，销毁后焦点会掉到别的进程
static void RestoreOwner() {
    if (!g_owner) return;
    EnableWindow(g_owner, TRUE);
    if (IsWindowVisible(g_owner)) SetForegroundWindow(g_owner);
}
Fonts  g_fonts;
int    g_dpi = 96;
double g_s = 1.0;
int    g_W = 600, g_H = 990;
HBRUSH g_editBrush = nullptr;

std::vector<Field> g_fields;
std::vector<std::pair<std::wstring, int>> g_mapOptions;
int    g_mapSel = 0;
int    g_deviceMode = 0;
int    g_colorMode = 4;   // 色阶：0 线性 1 平方根 2 幂律 3 对数 4 自动 5 双对数

RECT g_btnDevice = {}, g_btnMap = {}, g_btnAutostart = {}, g_btnSave = {}, g_btnCancel = {},
     g_btnLayout = {},
     g_btnMouse = {}, g_btnTablet = {}, g_btnOther = {}, g_btnAppearance = {},
     g_btnOpenDir = {}, g_btnRebuild = {};
RECT g_btnRules = {};
RECT g_btnColor[6] = {};   // 色阶六段
static const int kColorVal[6] = {4, 0, 1, 2, 3, 5};   // 按钮顺序 → 存储值
int  g_hover = -1;
int  g_scrollY = 0;      // 内容纵向滚动偏移
int  g_contentH = 0;     // 内容总高度
int  g_barH = 0;         // 底部按钮栏高度
int  g_winW0 = 0;        // 窗口初始宽度（宽度锁定）
bool g_scrollDrag = false;
int  g_dragY = 0;
int  g_dragScroll = 0;
const DWORD kSetStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;

std::wstring ModeName(int m) {
    switch (m) {
        case 1: return L"全部按鼠标 DPI";
        case 2: return L"全部按数位板尺寸";
        default: return L"自动识别笔输入";
    }
}

int S(int v) { return (int)lround(v * g_s); }

void BuildMapOptions() {
    g_mapOptions.clear();
    g_mapOptions.push_back({L"主显示器", 0});
    for (const auto& m : EnumMonitorList()) {
        wchar_t buf[128];
        swprintf_s(buf, L"显示器 %d %d×%d", m.index, m.rc.right - m.rc.left,
                   m.rc.bottom - m.rc.top);
        g_mapOptions.push_back({buf, m.index});
    }
    g_mapOptions.push_back({L"全部显示器", -1});
    g_mapSel = 0;
    for (int i = 0; i < (int)g_mapOptions.size(); ++i) {
        if (g_mapOptions[i].second == g_cfg.tabletMap) {
            g_mapSel = i;
            break;
        }
    }
}

void Layout() {
    // 重建字段时保留已经创建的输入框句柄，否则布局一变输入框就脱离管理
    std::vector<HWND> oldEdits;
    oldEdits.reserve(g_fields.size());
    for (auto& f : g_fields) oldEdits.push_back(f.edit);

    const int pad = S(26);
    const int labelX = pad;
    const int ctlX = pad + S(196);
    const int ctlW = S(176);   // 与按钮同宽
    const int rowH = S(26);    // 与按钮同高

    int rowY[8] = {S(104), S(140), S(176), S(602), S(638), S(822), S(856), S(890)};
    const wchar_t* labels[8] = {L"鼠标 DPI", L"数位板宽 毫米", L"数位板高 毫米",
                                L"每天刷新时间 小时", L"历史保留天数 0为永久",
                                L"影响点大小", L"影响点硬度", L"移动记录阈值"};
    int values[8] = {g_cfg.dpi, (int)lround(g_cfg.tabletWmm), (int)lround(g_cfg.tabletHmm),
                     g_cfg.dayStartHour, g_cfg.retentionDays,
                     g_cfg.cursorRange, g_cfg.cursorHardness, g_cfg.cursorSpeed};
    int mins[8] = {10, 10, 10, 0, 0, 1, 0, 1};
    int maxs[8] = {32000, 5000, 5000, 23, 36500, 256, 100, 1000};
    g_fields.clear();
    for (int i = 0; i < 8; ++i) {
        Field f;
        f.rc = {ctlX, rowY[i], ctlX + ctlW, rowY[i] + rowH};
        f.label = labels[i];
        f.value = values[i];
        f.minV = mins[i];
        f.maxV = maxs[i];
        f.decimal = (i == 7);   // 速度阈值用小数 cm/s
        g_fields.push_back(f);
    }
    for (size_t i = 0; i < g_fields.size() && i < oldEdits.size(); ++i)
        g_fields[i].edit = oldEdits[i];
    // 色阶六段按钮（自动 + 五种手动）
    {
        const int segW = (g_W - pad - ctlX) / 6;
        for (int i = 0; i < 6; ++i)
            g_btnColor[i] = {ctlX + segW * i, S(924), ctlX + segW * (i + 1), S(924) + rowH};
    }
    // 所有控件按钮统一大小（176x26）并左对齐到 ctlX
    const int btnW = S(176), btnH = S(26);
    g_btnDevice = {ctlX, S(218), ctlX + btnW, S(218) + btnH};
    g_btnMap = {ctlX, S(256), ctlX + btnW, S(256) + btnH};
    g_btnMouse = {ctlX, S(352), ctlX + btnW, S(352) + btnH};
    g_btnTablet = {ctlX, S(390), ctlX + btnW, S(390) + btnH};
    g_btnOther = {ctlX, S(428), ctlX + btnW, S(428) + btnH};
    g_btnAppearance = {ctlX, S(514), ctlX + btnW, S(514) + btnH};
    g_btnOpenDir = {ctlX, S(668), ctlX + btnW, S(668) + btnH};
    g_btnRebuild = {ctlX, S(736), ctlX + btnW, S(736) + btnH};
    // 开机启动左右拉通，与上方分隔线同宽
    g_btnRules = {ctlX, S(958), ctlX + btnW, S(958) + btnH};
    g_btnLayout = {ctlX, S(1032), ctlX + btnW, S(1032) + btnH};
    g_btnAutostart = {pad, S(1136), g_W - pad, S(1136) + S(30)};
    // 保存取消固定在底部栏内（不随内容滚动）
    const int barTop = g_H - g_barH;
    const int btnTop = barTop + (g_barH - S(34)) / 2;
    g_btnSave = {g_W - pad - S(212), btnTop, g_W - pad - S(112), btnTop + S(34)};
    g_btnCancel = {g_W - pad - S(100), btnTop, g_W - pad, btnTop + S(34)};
    (void)labelX;
}

void CreateEdits(HWND parent) {
    for (auto& f : g_fields) {
        DWORD style = WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL;
        if (!f.decimal) style |= ES_NUMBER;
        f.edit = CreateWindowExW(0, L"EDIT", L"", style, f.rc.left, f.rc.top,
                                 f.rc.right - f.rc.left, f.rc.bottom - f.rc.top, parent, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
        if (f.edit) {
            SendMessageW(f.edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(S(7), S(7)));
            SendMessageW(f.edit, WM_SETFONT, (WPARAM)g_fonts.body, TRUE);
            wchar_t buf[32];
            if (f.decimal) swprintf_s(buf, L"%.1f", f.value / 100.0);
            else swprintf_s(buf, L"%d", f.value);
            SetWindowTextW(f.edit, buf);
        }
    }
}

int  ViewH() { return std::max(0, g_H - g_barH); }

RECT ScrollTrack() {
    return {g_W - S(10), 0, g_W - S(2), ViewH()};
}

RECT ScrollThumb() {
    const RECT tr = ScrollTrack();
    const int viewH = tr.bottom - tr.top;
    if (g_contentH <= viewH || viewH <= 0) return RECT{0, 0, 0, 0};
    const int maxScroll = g_contentH - viewH;
    int th = (int)((long long)viewH * viewH / g_contentH);
    th = std::clamp(th, S(24), viewH);
    const int ty = tr.top + (viewH - th) * g_scrollY / std::max(1, maxScroll);
    return {tr.left, ty, tr.right, ty + th};
}

void UpdateScroll() {
    const int viewH = std::max(1, g_H - g_barH);
    const int maxScroll = std::max(0, g_contentH - viewH);
    g_scrollY = std::clamp(g_scrollY, 0, maxScroll);
    for (auto& f : g_fields) {
        if (!f.edit) continue;
        const int y = f.rc.top - g_scrollY;
        const int h = f.rc.bottom - f.rc.top;
        SetWindowPos(f.edit, nullptr, f.rc.left, y, f.rc.right - f.rc.left, h,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        // 只有完整落在可视区内才显示，避免输入框画到底部按钮栏上面
        ShowWindow(f.edit, (y >= 0 && y + h <= viewH) ? SW_SHOW : SW_HIDE);
    }
}

int ReadField(int i) {
    if (i < 0 || i >= (int)g_fields.size() || !g_fields[i].edit) return 0;
    wchar_t buf[32] = {};
    GetWindowTextW(g_fields[i].edit, buf, 32);
    int v;
    if (g_fields[i].decimal) {
        double d = wcstod(buf, nullptr);
        if (buf[0] == 0) d = g_fields[i].value / 100.0;
        v = (int)lround(d * 100.0);
    } else {
        v = (int)wcstol(buf, nullptr, 10);
        if (buf[0] == 0) v = g_fields[i].value;
    }
    return std::clamp(v, g_fields[i].minV, g_fields[i].maxV);
}

void DrawButton(HDC dc, const RECT& rc, const std::wstring& text, bool active, bool hover) {
    // active = 重要按钮（保存）→ 高光色；其余 → 主题色（背景）
    COLORREF fill = active ? theme::Hot : theme::Bg;
    if (hover) fill = theme::Mix(fill, active ? theme::OnFill(theme::Hot) : theme::Text, 0.14);
    FillRectC(dc, rc, fill);
    FrameRectC(dc, rc, active ? theme::OnFill(theme::Hot) : theme::Border, 1);
    DrawTextC(dc, text, rc, g_fonts.body,
              active ? theme::OnFill(theme::Hot) : theme::Text,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

void DrawLabel(HDC dc, int x, int y, const std::wstring& s) {
    RECT r = {x, y, x + S(600), y + S(24)};
    DrawTextLeft(dc, s, r, g_fonts.body, theme::Text);
}

void DrawSmall(HDC dc, int x, int y, const std::wstring& s, COLORREF c = theme::TextDim) {
    RECT r = {x, y, x + S(720), y + S(20)};
    DrawTextLeft(dc, s, r, g_fonts.tiny, c);
}

void DrawHint(HDC dc, int x, int y, const std::wstring& s) {
    RECT r = {x, y, x + S(400), y + S(22)};
    DrawTextLeft(dc, s, r, g_fonts.tiny, theme::TextFaint);
}

void Section(HDC dc, int y, const std::wstring& title) {
    DrawSmall(dc, S(26), y, title, theme::Text);
    HLineC(dc, S(26), g_W - S(26), y + S(22), theme::Mix(theme::Bg, theme::Border, 0.35));
}

void PaintAll(HDC dc) {
    RECT tr = {S(26), S(14), g_W - S(26), S(50)};
    DrawTextLeft(dc, L"设置", tr, g_fonts.title, theme::Text);
    DrawSmall(dc, S(26), S(48), L"MouseKeyboard-Stattrack v" APP_VERSION, theme::TextFaint);

    // ---- 设备与距离换算 ----
    Section(dc, S(80), L"记录设置");
    for (int i = 0; i < 3; ++i) DrawLabel(dc, S(26), g_fields[i].rc.top + S(2), g_fields[i].label);
    DrawHint(dc, S(26) + S(196) + S(186), S(104) + S(3), L"像素 ÷ DPI × 0.0254 = 米");
    DrawHint(dc, S(26) + S(196) + S(186), S(176) + S(3), L"数位板有效区域");

    // 输入框边框用边框色（用自绘替代 WS_BORDER，颜色才可控）
    for (const auto& f : g_fields) {
        RECT fr = f.rc;
        InflateRect(&fr, 1, 1);
        FrameRectC(dc, fr, theme::Border, 1);
    }

    DrawLabel(dc, S(26), S(222), L"移动换算方式");
    DrawButton(dc, g_btnDevice, ModeName(g_deviceMode), false, g_hover == 1);
    DrawLabel(dc, S(26), S(260), L"数位板映射到");
    {
        std::wstring txt = g_mapOptions.empty() ? L"主显示器" : g_mapOptions[g_mapSel].first;
        DrawButton(dc, g_btnMap, txt, false, g_hover == 2);
    }
    DrawHint(dc, S(26), S(292), L"以管理员权限运行，游戏中才能捕获按键与鼠标的移动");

    // ---- 设备 ----
    Section(dc, S(324), L"设备");
    DrawLabel(dc, S(26), S(356), L"鼠标");
    { RECT r = {S(26) + S(70), S(358), S(26) + S(196) - S(8), S(358) + S(20)};
      DrawTextLeft(dc, std::to_wstring(devices::CountMouse()) + L" 台", r, g_fonts.tiny, theme::TextDim); }
    DrawButton(dc, g_btnMouse, L"选择设备", false, g_hover == 8);
    DrawLabel(dc, S(26), S(394), L"数位板");
    { RECT r = {S(26) + S(70), S(396), S(26) + S(196) - S(8), S(396) + S(20)};
      DrawTextLeft(dc, std::to_wstring(devices::CountTablet()) + L" 台", r, g_fonts.tiny, theme::TextDim); }
    DrawButton(dc, g_btnTablet, L"选择设备", false, g_hover == 9);
    {
        std::wstring other = L"列出所有设备";
        std::wstring names;
        int n = 0;
        for (const auto& e : devices::SnapshotAll()) {
            if (!e.manual) continue;
            if (n) names += L", ";
            names += e.name;
            ++n;
        }
        if (n) other = L"其他设备(" + names + L")";
        DrawButton(dc, g_btnOther, other, false, g_hover == 10);
    }
    DrawSmall(dc, S(26), S(462), L"未勾选的设备默认计入鼠标。数位板按板面尺寸换算笔的移动", theme::TextFaint);

    // ---- 外观 ----
    Section(dc, S(490), L"外观");
    DrawLabel(dc, S(26), S(516), L"配色");
    {
        // 5 个很扁的色块（主题 / 高光 / 低光 / 边框 / 字体），与"配色"同行
        const theme::Palette& pl = theme::CurrentPalette();
        const COLORREF swz[5] = {pl.primary, pl.hot, pl.bg, pl.border, pl.text};
        const int x0 = S(96);
        const int w = S(18), gap = S(5), h = S(8);
        const int top = S(520);
        int x = x0;
        for (int i = 0; i < 5; ++i) {
            RECT r = {x, top, x + w, top + h};
            FillRectC(dc, r, swz[i]);
            FrameRectC(dc, r, theme::Border, 1);
            x += w + gap;
        }
        // 下方热力图色带：宽度与上面 5 个色块的总宽完全一致
        RECT band = {x0, top + h + S(3), x - gap, top + h + S(3) + h};
        for (int bx = band.left; bx < band.right; ++bx) {
            double pos = (double)(bx - band.left) / (double)(band.right - band.left);
            FillRectC(dc, {bx, band.top, bx + 1, band.bottom}, theme::HeatAt(pos));
        }
        FrameRectC(dc, band, theme::Border, 1);
    }
    DrawButton(dc, g_btnAppearance, L"自定义配色", false, g_hover == 11);

    // ---- 记录规则 ----
    Section(dc, S(574), L"记录规则");
    for (int i = 3; i < 5; ++i) DrawLabel(dc, S(26), g_fields[i].rc.top + S(2), g_fields[i].label);
    DrawSmall(dc, S(26), S(668), L"数据目录");
    DrawSmall(dc, S(26), S(690), GetDataDir(), theme::TextFaint);
    DrawButton(dc, g_btnOpenDir, L"打开数据目录", false, g_hover == 3);
    DrawLabel(dc, S(26), S(740), L"总计");
    DrawButton(dc, g_btnRebuild, L"按日文件重算总计", false, g_hover == 4);
    DrawSmall(dc, S(26), S(762), L"仅在总计异常时使用，会覆盖 total.dat", theme::TextFaint);

    // ---- 光标热力图 ----
    Section(dc, S(790), L"光标热力图");
    {
        const int rightX = S(26) + S(196) + S(186);
        for (int i = 5; i < 8; ++i) DrawLabel(dc, S(26), g_fields[i].rc.top + S(2), g_fields[i].label);
        DrawHint(dc, rightX, g_fields[5].rc.top + S(3), L"光点半径");
        DrawHint(dc, rightX, g_fields[6].rc.top + S(3), L"光点柔和度");
        DrawHint(dc, rightX, g_fields[7].rc.top + S(3), L"单位: cm/s");

        // 色阶六段：自动 线性 平方根 幂律 对数 双对数
        DrawLabel(dc, S(26), S(926), L"显示方式");
        static const wchar_t* kNames[6] = {L"自动", L"线性", L"平方根", L"幂律", L"对数", L"双对数"};
        for (int i = 0; i < 6; ++i) {
            const RECT& r = g_btnColor[i];
            const bool sel = (kColorVal[i] == g_colorMode);
            const bool hov = (g_hover == 12 + i);
            COLORREF fill = sel ? theme::Hot : theme::Bg;
            if (hov) fill = theme::Mix(fill, sel ? theme::OnFill(theme::Hot) : theme::Text, 0.14);
            FillRectC(dc, r, fill);
            FrameRectC(dc, r, sel ? theme::OnFill(theme::Hot) : theme::Border, 1);
            DrawTextC(dc, kNames[i], r, g_fonts.tiny, sel ? theme::OnFill(theme::Hot) : theme::Text,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        DrawLabel(dc, S(26), S(960), L"特殊程序");
        DrawButton(dc, g_btnRules, L"添加/删除程序", false, g_hover == 18);
        DrawHint(dc, rightX, S(963), L"详细更改程序记录");
    }

    // ---- 布局 ----
    Section(dc, S(1008), L"布局");
    DrawButton(dc, g_btnLayout, L"布局管理器", false, g_hover == 19);
    DrawHint(dc, S(26) + S(196) + S(186), S(1037), L"自定义元素位置和大小");

    // ---- 启动与运行 ----
    Section(dc, S(1108), L"启动与运行");
    {
        // 开机启动是“状态开关”而不是重要动作：底色保持主题色，用高光色描边/文字表示已开启
        const bool on = app::AutostartEnabled();
        const RECT& r = g_btnAutostart;
        FillRectC(dc, r, g_hover == 5 ? theme::Mix(theme::Bg, theme::Text, 0.10) : theme::Bg);
        FrameRectC(dc, r, on ? theme::Hot : theme::Border, 1);
        DrawTextC(dc, on ? L"开机启动：已开启" : L"开机启动：未开启", r, g_fonts.body,
                  on ? theme::Hot : theme::Text);
    }
    DrawSmall(dc, S(26), S(1178), L"以任务计划 " APP_TASK_NAME L" 在登录时以最高权限启动，不会弹出 UAC");

    // ---- 状态 ----
    auto st = input::Status();
    std::wstring hooks = st.hooksOK ? L"钩子正常" : L"钩子异常，需重启程序";
    std::wstring raw = st.rawActive ? (L"Raw Input 正常：" + devices::LastActiveName())
                                     : L"Raw Input 暂无数据 请晃晃设备";
    DrawSmall(dc, S(26), S(1204), L"状态 · " + hooks + L" · " + raw, theme::TextDim);
    DrawSmall(dc, S(26), S(1224), L"鼠标 " + std::to_wstring(devices::CountMouse()) + L" 个 数位板 " +
              std::to_wstring(devices::CountTablet()) + L" 个", theme::TextFaint);

}

int HitTest(POINT pt) {
    if (PtInRect(&g_btnSave, pt)) return 6;
    if (PtInRect(&g_btnCancel, pt)) return 7;
    if (pt.y >= g_H - g_barH) return -1;   // 底部栏区域只响应保存取消
    POINT q = {pt.x, pt.y + g_scrollY};
    pt = q;
    if (PtInRect(&g_btnDevice, pt)) return 1;
    if (PtInRect(&g_btnMap, pt)) return 2;
    if (PtInRect(&g_btnOpenDir, pt)) return 3;
    if (PtInRect(&g_btnRebuild, pt)) return 4;
    if (PtInRect(&g_btnAutostart, pt)) return 5;
    if (PtInRect(&g_btnMouse, pt)) return 8;
    if (PtInRect(&g_btnTablet, pt)) return 9;
    if (PtInRect(&g_btnOther, pt)) return 10;
    if (PtInRect(&g_btnAppearance, pt)) return 11;
    if (PtInRect(&g_btnRules, pt)) return 18;
    if (PtInRect(&g_btnLayout, pt)) return 19;
    for (int i = 0; i < 6; ++i)
        if (PtInRect(&g_btnColor[i], pt)) return 12 + i;
    return -1;
}

void ApplyAndClose() {
    g_cfg.dpi = ReadField(0);
    g_cfg.tabletWmm = (double)ReadField(1);
    g_cfg.tabletHmm = (double)ReadField(2);
    g_cfg.dayStartHour = ReadField(3);
    g_cfg.retentionDays = ReadField(4);
    g_cfg.cursorRange = ReadField(5);
    g_cfg.cursorHardness = ReadField(6);
    g_cfg.cursorSpeed = ReadField(7);
    g_cfg.cursorColorMode = g_colorMode;
    g_cfg.deviceMode = g_deviceMode;
    g_cfg.tabletMap = g_mapOptions.empty() ? 0 : g_mapOptions[g_mapSel].second;
    SaveSettings();
    devices::Save();
    app::ApplySettings();
    RestoreOwner();
    DestroyWindow(g_hwnd);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = hwnd;
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
            COLORREF bcolor = theme::Primary;
            DwmSetWindowAttribute(hwnd, 34, &bcolor, sizeof(bcolor));
            COLORREF capc = theme::Bg;
            DwmSetWindowAttribute(hwnd, 35, &capc, sizeof(capc));
            COLORREF txtc = theme::Text;
            DwmSetWindowAttribute(hwnd, 36, &txtc, sizeof(txtc));
            g_dpi = DpiOf(hwnd);
            g_s = g_dpi / 96.0;
            g_W = S(600);
            g_contentH = S(1288);
            g_barH = S(56);
            g_H = S(1000);   // 默认窗口高度，内容超出部分靠滚动
            g_scrollY = 0;
            RECT rc = {0, 0, g_W, g_H};
            AdjustWindowRectExForDpi(&rc, kSetStyle, FALSE, 0, g_dpi);
            g_winW0 = rc.right - rc.left;
            SetWindowPos(hwnd, HWND_TOP, 0, 0, g_winW0, rc.bottom - rc.top,
                         SWP_NOMOVE | SWP_NOACTIVATE);
            CreateFonts(g_fonts, g_dpi);
            g_editBrush = CreateSolidBrush(theme::PanelBg);   // 输入框填充 = 低光色
            g_deviceMode = g_cfg.deviceMode;
            g_colorMode = g_cfg.cursorColorMode;
            BuildMapOptions();
            Layout();
            CreateEdits(hwnd);
            UpdateScroll();
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            BackBuffer bb;
            if (bb.Begin(hwnd)) {
                FillRectC(bb.dc, {0, 0, bb.w, bb.h}, theme::Bg);
                const int viewH = std::max(0, g_H - g_barH);
                SaveDC(bb.dc);
                IntersectClipRect(bb.dc, 0, 0, bb.w, viewH);
                SetViewportOrgEx(bb.dc, 0, -g_scrollY, nullptr);
                PaintAll(bb.dc);
                SetViewportOrgEx(bb.dc, 0, 0, nullptr);
                RestoreDC(bb.dc, -1);
                // 自绘滚动条：滑块用高光色
                if (g_contentH > viewH && viewH > 0) {
                    const RECT tr = ScrollTrack();
                    const RECT th = ScrollThumb();
                    FillRectC(bb.dc, tr, theme::Mix(theme::Bg, theme::Border, 0.22));
                    FillRectC(bb.dc, th, theme::Hot);
                }
                // 底部按钮栏（不随内容滚动）
                FillRectC(bb.dc, {0, viewH, bb.w, bb.h}, theme::Bg);
                HLineC(bb.dc, S(26), g_W - S(26), viewH,
                       theme::Mix(theme::Bg, theme::Border, 0.35));
                DrawButton(bb.dc, g_btnSave, L"保存", true, g_hover == 6);
                DrawButton(bb.dc, g_btnCancel, L"取消", false, g_hover == 7);
                BitBlt(dc, 0, 0, bb.w, bb.h, bb.dc, 0, 0, SRCCOPY);
                bb.End();
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SIZE: {
            g_W = LOWORD(lParam);
            g_H = HIWORD(lParam);
            Layout();
            UpdateScroll();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const int notches = GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA;
            g_scrollY -= notches * S(48);
            UpdateScroll();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = (MINMAXINFO*)lParam;
            if (g_winW0 > 0) {
                mmi->ptMinTrackSize.x = g_winW0;
                mmi->ptMaxTrackSize.x = g_winW0;
            }
            mmi->ptMinTrackSize.y = S(260);
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wParam;
            SetBkColor(dc, RGB(0x22, 0x24, 0x31));
            SetTextColor(dc, theme::Text);
            return (LRESULT)g_editBrush;
        }
        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (g_scrollDrag) {
                const RECT tr = ScrollTrack();
                const RECT th = ScrollThumb();
                const int viewH = tr.bottom - tr.top;
                const int maxScroll = std::max(0, g_contentH - viewH);
                const int travel = std::max(1, viewH - (int)(th.bottom - th.top));
                g_scrollY = g_dragScroll + (pt.y - g_dragY) * maxScroll / travel;
                UpdateScroll();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            int h = HitTest(pt);
            if (h != g_hover) {
                g_hover = h;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, h >= 0 ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const RECT tr = ScrollTrack();
            if (g_contentH > ViewH() && PtInRect(&tr, pt)) {
                const RECT th = ScrollThumb();
                if (PtInRect(&th, pt)) {
                    g_scrollDrag = true;
                    g_dragY = pt.y;
                    g_dragScroll = g_scrollY;
                    SetCapture(hwnd);
                } else {
                    // 点轨道：翻页
                    g_scrollY += (pt.y < th.top) ? -ViewH() : ViewH();
                    UpdateScroll();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (g_scrollDrag) {
                g_scrollDrag = false;
                ReleaseCapture();
            }
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            {
                const int hit = HitTest(pt);
                if (hit >= 12 && hit <= 17) {
                    g_colorMode = kColorVal[hit - 12];
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            switch (HitTest(pt)) {
                case 1:
                    g_deviceMode = (g_deviceMode + 1) % 3;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                case 2:
                    if (!g_mapOptions.empty()) g_mapSel = (g_mapSel + 1) % (int)g_mapOptions.size();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                case 3:
                    ShellExecuteW(nullptr, L"open", GetDataDir().c_str(), nullptr, nullptr,
                                  SW_SHOWNORMAL);
                    return 0;
                case 4:
                    store::RebuildTotal();
                    MessageBoxW(hwnd, L"总计已按日文件重算完成。", APP_NAME,
                                MB_OK | MB_ICONINFORMATION);
                    return 0;
                case 8:
                    devpicker::Open(hwnd, devpicker::Mode::Mouse);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                case 9:
                    devpicker::Open(hwnd, devpicker::Mode::Tablet);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                case 10:
                    devpicker::Open(hwnd, devpicker::Mode::All);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                case 18:
                    rulesui::Open(g_hwnd);
                    return 0;
                case 19:
                    layoutui::Open(g_hwnd);
                    return 0;
                case 11:
                    appearance::Open(hwnd);
                    return 0;
                case 5:
                    app::ToggleAutostart();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                case 6:
                    ApplyAndClose();
                    return 0;
                case 7:
                    RestoreOwner();
                    DestroyWindow(hwnd);
                    return 0;
                default:
                    break;
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                RestoreOwner();
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            RestoreOwner();
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            DestroyFonts(g_fonts);
            if (g_editBrush) {
                DeleteObject(g_editBrush);
                g_editBrush = nullptr;
            }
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
    wc.lpszClassName = APP_CLASS_SET;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    wc.style = 0;
    RegisterClassExW(&wc);
}

void Open(HWND owner) {
    if (g_hwnd) {
        SetForegroundWindow(g_hwnd);
        return;
    }
    g_owner = owner;
    g_hwnd = CreateWindowExW(0, APP_CLASS_SET, L"设置", kSetStyle,
                             CW_USEDEFAULT, CW_USEDEFAULT, S(600), S(1000), owner, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    if (!g_hwnd) return;
    appicon::ApplyToWindow(g_hwnd);

    RECT orc = {}, wr = {};
    GetWindowRect(owner, &orc);
    GetWindowRect(g_hwnd, &wr);
    int w = wr.right - wr.left, h = wr.bottom - wr.top;
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;
    HMONITOR mon = MonitorFromRect(&orc, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    x = std::clamp<int>(x, (int)mi.rcWork.left + 8,
                        std::max<int>((int)mi.rcWork.left + 8, (int)mi.rcWork.right - w - 8));
    y = std::clamp<int>(y, (int)mi.rcWork.top + 8,
                        std::max<int>((int)mi.rcWork.top + 8, (int)mi.rcWork.bottom - h - 8));
    // 高度不超过屏幕工作区，超出部分靠滚动
    const int maxH = (int)(mi.rcWork.bottom - mi.rcWork.top) - 40;
    if (h > maxH) h = maxH;
    SetWindowPos(g_hwnd, HWND_TOP, x, y, w, h, SWP_NOACTIVATE);
    UpdateScroll();
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    EnableWindow(owner, FALSE);
    {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(g_hwnd, 20, &dark, sizeof(dark));
        COLORREF bc = theme::Primary;
        DwmSetWindowAttribute(g_hwnd, 34, &bc, sizeof(bc));
    }
    SetForegroundWindow(g_hwnd);
}

void Close() {
    if (g_hwnd) DestroyWindow(g_hwnd);
}

bool IsOpen() { return g_hwnd != nullptr; }

} // namespace settings_ui
