#include "core/config.h"
#include "core/util.h"

Settings g_cfg;

// "RRGGBB" / "#RRGGBB" <-> 0xRRGGBB 整数
static int IniGetColor(const std::wstring& f, const wchar_t* sec, const wchar_t* key, int def) {
    std::wstring s = IniGetStr(f, sec, key, L"");
    if (s.empty()) return def;
    if (s[0] == L'#') s.erase(0, 1);
    if (s.size() != 6) return def;
    int v = 0;
    for (wchar_t ch : s) {
        int d;
        if (ch >= L'0' && ch <= L'9') d = ch - L'0';
        else if (ch >= L'a' && ch <= L'f') d = ch - L'a' + 10;
        else if (ch >= L'A' && ch <= L'F') d = ch - L'A' + 10;
        else return def;
        v = v * 16 + d;
    }
    return v;
}

static void IniSetColor(const std::wstring& f, const wchar_t* sec, const wchar_t* key, int rgb) {
    wchar_t buf[16];
    swprintf_s(buf, L"%02X%02X%02X", (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
    IniSetStr(f, sec, key, buf);
}

void LoadSettings() {
    const std::wstring f = GetSettingsPath();
    g_cfg.dpi = IniGetInt(f, L"device", L"dpi", 800);
    if (g_cfg.dpi < 10) g_cfg.dpi = 800;
    g_cfg.tabletWmm = IniGetInt(f, L"device", L"tablet_w", 250);
    g_cfg.tabletHmm = IniGetInt(f, L"device", L"tablet_h", 150);
    if (g_cfg.tabletWmm < 10) g_cfg.tabletWmm = 250;
    if (g_cfg.tabletHmm < 10) g_cfg.tabletHmm = 150;
    g_cfg.deviceMode = IniGetInt(f, L"device", L"mode", 0);
    g_cfg.deviceMode = std::clamp(g_cfg.deviceMode, 0, 2);
    g_cfg.tabletMap = IniGetInt(f, L"device", L"tablet_map", 0);
    g_cfg.dayStartHour = IniGetInt(f, L"time", L"day_start", 5);
    g_cfg.dayStartHour = std::clamp(g_cfg.dayStartHour, 0, 23);
    g_cfg.retentionDays = IniGetInt(f, L"data", L"retention_days", 0);
    if (g_cfg.retentionDays < 0) g_cfg.retentionDays = 0;
    g_cfg.paused = IniGetInt(f, L"state", L"paused", 0);
    g_cfg.firstRunDone = IniGetInt(f, L"state", L"first_run_done", 0);
    g_cfg.autoInstallTask = IniGetInt(f, L"startup", L"auto_install", 1);
    // 配色：旧配置里已有的颜色原样保留，新加的字段（字体色）用新版默认值
    g_cfg.themePrimary = IniGetColor(f, L"theme", L"primary", 0x1a1b26);
    g_cfg.themeHot     = IniGetColor(f, L"theme", L"hot", 0x6d8ff2);
    g_cfg.themeBg      = IniGetColor(f, L"theme", L"bg", 0x13141c);
    g_cfg.themeBorder  = IniGetColor(f, L"theme", L"border", 0x6f7899);
    g_cfg.themeText    = IniGetColor(f, L"theme", L"text", 0xcdd2e6);
    // 光标热力图
    g_cfg.cursorRange = std::clamp(IniGetInt(f, L"cursorheat", L"range", 10), 1, 256);
    g_cfg.cursorHardness = std::clamp(IniGetInt(f, L"cursorheat", L"hardness", 0), 0, 100);
    g_cfg.cursorSpeed = IniGetInt(f, L"cursorheat", L"speed", 50);
    if (g_cfg.cursorSpeed < 1) g_cfg.cursorSpeed = 1;
    g_cfg.cursorColorMode = std::clamp(IniGetInt(f, L"cursorheat", L"color", 1), 0, 3);
    g_cfg.winX = IniGetInt(f, L"window", L"x", INT_MIN);
    g_cfg.winScale = IniGetInt(f, L"window", L"scale", 80);
    if (g_cfg.winScale < 50) g_cfg.winScale = 50;
    if (g_cfg.winScale > 200) g_cfg.winScale = 200;
    g_cfg.winY = IniGetInt(f, L"window", L"y", INT_MIN);
}

void SaveSettings() {
    const std::wstring f = GetSettingsPath();
    IniSetInt(f, L"device", L"dpi", g_cfg.dpi);
    IniSetInt(f, L"device", L"tablet_w", (int)lround(g_cfg.tabletWmm));
    IniSetInt(f, L"device", L"tablet_h", (int)lround(g_cfg.tabletHmm));
    IniSetInt(f, L"device", L"mode", g_cfg.deviceMode);
    IniSetInt(f, L"device", L"tablet_map", g_cfg.tabletMap);
    IniSetInt(f, L"time", L"day_start", g_cfg.dayStartHour);
    IniSetInt(f, L"data", L"retention_days", g_cfg.retentionDays);
    IniSetInt(f, L"state", L"paused", g_cfg.paused);
    IniSetInt(f, L"state", L"first_run_done", g_cfg.firstRunDone);
    IniSetInt(f, L"startup", L"auto_install", g_cfg.autoInstallTask);
    IniSetColor(f, L"theme", L"primary", g_cfg.themePrimary);
    IniSetColor(f, L"theme", L"hot", g_cfg.themeHot);
    IniSetColor(f, L"theme", L"bg", g_cfg.themeBg);
    IniSetColor(f, L"theme", L"border", g_cfg.themeBorder);
    IniSetColor(f, L"theme", L"text", g_cfg.themeText);
    IniSetInt(f, L"cursorheat", L"range", g_cfg.cursorRange);
    IniSetInt(f, L"cursorheat", L"hardness", g_cfg.cursorHardness);
    IniSetInt(f, L"cursorheat", L"speed", g_cfg.cursorSpeed);
    IniSetInt(f, L"cursorheat", L"color", g_cfg.cursorColorMode);
}

static COLORREF FromInt(int rgb) {
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

theme::Palette PaletteFromSettings() {
    theme::Palette p;
    p.primary = FromInt(g_cfg.themePrimary);
    p.hot     = FromInt(g_cfg.themeHot);
    p.bg      = FromInt(g_cfg.themeBg);
    p.border  = FromInt(g_cfg.themeBorder);
    p.text    = FromInt(g_cfg.themeText);
    return p;
}

void SaveWindowPos(HWND hwnd) {
    if (!hwnd) return;
    RECT rc{};
    // 最小化 / 隐藏时 GetWindowRect 会给出 (-32000,-32000) 这类哨兵值，
    // 必须取「还原后的位置」，否则下次启动主界面会被放到屏幕外。
    if (IsIconic(hwnd) || !IsWindowVisible(hwnd)) {
        WINDOWPLACEMENT wp = {sizeof(wp)};
        if (!GetWindowPlacement(hwnd, &wp)) return;
        rc = wp.rcNormalPosition;
    } else if (!GetWindowRect(hwnd, &rc)) {
        return;
    }
    if (rc.left <= -30000 || rc.top <= -30000) return;   // 经典最小化哨兵值
    if (!IsRectMostlyOnScreen(rc)) return;               // 明显在屏幕外就保留旧值
    g_cfg.winX = rc.left;
    g_cfg.winY = rc.top;
    const std::wstring f = GetSettingsPath();
    IniSetInt(f, L"window", L"x", g_cfg.winX);
    IniSetInt(f, L"window", L"scale", g_cfg.winScale);
    IniSetInt(f, L"window", L"y", g_cfg.winY);
}

struct MonitorEnumCtx {
    std::vector<MonitorInfo>* out;
    int index = 0;
};

static BOOL CALLBACK MonitorEnumProc(HMONITOR hMon, HDC, LPRECT rc, LPARAM lp) {
    auto* ctx = reinterpret_cast<MonitorEnumCtx*>(lp);
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) return TRUE;
    MonitorInfo info;
    info.index = ++ctx->index;
    info.rc = *rc;
    info.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    info.name = mi.szDevice;
    wchar_t buf[128];
    swprintf_s(buf, L"显示器 %d (%d×%d)%s", info.index, rc->right - rc->left, rc->bottom - rc->top,
               info.primary ? L" 主屏" : L"");
    info.label = buf;
    ctx->out->push_back(info);
    return TRUE;
}

std::vector<MonitorInfo> EnumMonitorList() {
    std::vector<MonitorInfo> list;
    MonitorEnumCtx ctx{&list};
    EnumDisplayMonitors(nullptr, nullptr, MonitorEnumProc, (LPARAM)&ctx);
    return list;
}

RECT MapRectForTablet(int tabletMap) {
    RECT r = {};
    if (tabletMap == -1) {
        r.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
        r.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        r.right = r.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
        r.bottom = r.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
        return r;
    }
    auto list = EnumMonitorList();
    for (const auto& m : list) {
        if (m.index == tabletMap) return m.rc;
    }
    // 默认主显示器
    for (const auto& m : list) {
        if (m.primary) return m.rc;
    }
    r.right = GetSystemMetrics(SM_CXSCREEN);
    r.bottom = GetSystemMetrics(SM_CYSCREEN);
    return r;
}
