#include "config.h"
#include "util.h"

Settings g_cfg;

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
    g_cfg.winX = IniGetInt(f, L"window", L"x", INT_MIN);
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
}

void SaveWindowPos(HWND hwnd) {
    RECT rc;
    if (!GetWindowRect(hwnd, &rc)) return;
    g_cfg.winX = rc.left;
    g_cfg.winY = rc.top;
    const std::wstring f = GetSettingsPath();
    IniSetInt(f, L"window", L"x", g_cfg.winX);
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
