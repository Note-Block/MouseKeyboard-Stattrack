#include "app/app.h"
#include "ui/appicon.h"
#include "ui/about.h"
#include "ui/rulesui.h"
#include "core/rules.h"

#include "app/autostart.h"
#include "ui/calendar.h"
#include "ui/appearance.h"
#include "core/config.h"
#include "input/devices.h"
#include "ui/devpicker.h"
#include "ui/firstrun.h"
#include "ui/heatgrad.h"
#include "input/input.h"
#include "ui/settings.h"
#include "store/store.h"
#include "store/cursor.h"
#include "ui/theme.h"
#include "ui/ui.h"
#include "ui/panelayout.h"
#include "ui/layoutui.h"
#include "core/util.h"

#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")


namespace {

HWND  g_main = nullptr;
HICON g_iconBig = nullptr;
HICON g_iconSmall = nullptr;
bool  g_trayAdded = false;
bool  g_autostart = false;
UINT  g_msgTaskbarCreated = 0;
HANDLE g_mutex = nullptr;

enum MenuId : UINT {
    ID_SHOW = 1001,
    ID_SETTINGS = 1002,
    ID_PAUSE = 1003,
    ID_AUTOSTART = 1004,
    ID_QUIT = 1005,
    ID_RESET_PAGE = 1006,
    ID_FIRSTRUN = 1007,
    ID_CENTER = 1008,
    ID_ABOUT = 1009,
};

void UpdateTrayTip() {
    if (!g_trayAdded || !g_main) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_main;
    nid.uID = 1;
    nid.uFlags = NIF_TIP;
    Counts c;
    store::GetDay(store::TodayKey(), c);
    std::wstring tip = APP_NAME L"\n今日 键盘 " + FmtU64(c.keys) + L" 次 · 移动 " +
                       FmtDist(c.moveM, 2) + L" m";
    if (input::Paused()) tip = APP_NAME L"\n已暂停记录";
    wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

// 只更新托盘图标的快捷函数
void TrayRefreshIcon() {
    if (!g_trayAdded || !g_main) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_main;
    nid.uID = 1;
    nid.uFlags = NIF_ICON;
    nid.hIcon = g_iconSmall ? g_iconSmall : g_iconBig;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayAdd() {
    if (g_trayAdded || !g_main) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_main;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = g_iconSmall ? g_iconSmall : g_iconBig;
    wcsncpy_s(nid.szTip, APP_NAME, _TRUNCATE);
    if (!Shell_NotifyIconW(NIM_ADD, &nid)) return;
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
    g_trayAdded = true;
    UpdateTrayTip();
}

void TrayRemove() {
    if (!g_trayAdded || !g_main) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_main;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g_trayAdded = false;
}

void ShowTrayMenu() {
    HMENU m = CreatePopupMenu();
    bool visible = IsWindowVisible(ui::Window()) != FALSE;
    AppendMenuW(m, MF_STRING | (visible ? MF_CHECKED : 0), ID_SHOW, L"显示统计窗口");
    AppendMenuW(m, MF_STRING, ID_RESET_PAGE, L"回到总计页");
    AppendMenuW(m, MF_STRING, ID_CENTER, L"窗口回到屏幕中央");
    AppendMenuW(m, MF_STRING, ID_SETTINGS, L"设置");
    AppendMenuW(m, MF_STRING, ID_ABOUT, L"关于");
    AppendMenuW(m, MF_STRING, ID_FIRSTRUN, L"首次使用说明");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (input::Paused() ? MF_CHECKED : 0), ID_PAUSE, L"暂停记录");
    AppendMenuW(m, MF_STRING | (g_autostart ? MF_CHECKED : 0), ID_AUTOSTART, L"开机启动");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_QUIT, L"退出");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_main);
    TrackPopupMenu(m, TPM_LEFTALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_main, nullptr);
    DestroyMenu(m);
    PostMessageW(g_main, WM_NULL, 0, 0);
}

void ApplyRuntimeSettings() {
    input::Configure();
    store::ApplyRetention();
    g_autostart = autostart::Query();
    UpdateTrayTip();
}

} // namespace

namespace app {

HWND MainWindow() { return g_main; }

void ShowMainWindow() {
    HWND w = ui::Window();
    if (!w) return;
    if (IsWindowVisible(w) && !IsIconic(w)) {
        SetForegroundWindow(w); // 已经打开：只放到前面，不重置页码
        return;
    }
    ui::ShowWindow_(true);
}

void HideMainWindow() {
    if (!g_main) return;
    calendar::Close();
    ui::ShowWindow_(false);
}

void ToggleMainWindow() {
    HWND w = ui::Window();
    if (!w) return;
    if (IsWindowVisible(w) && !IsIconic(w)) {
        HideMainWindow();
    } else {
        ShowMainWindow();
    }
}

void RefreshTray() { UpdateTrayTip(); }

bool AutostartEnabled() { return g_autostart; }

void ToggleAutostart() {
    bool target = !autostart::Query();
    bool ok = target ? autostart::Enable() : autostart::Disable();
    g_autostart = autostart::Query();
    if (!ok) {
        MessageBoxW(g_main,
                    target ? L"创建开机启动任务失败。请确认程序以管理员权限运行。"
                           : L"删除开机启动任务失败。请确认程序以管理员权限运行。",
                    APP_NAME, MB_OK | MB_ICONWARNING);
    }
    UpdateTrayTip();
}

void OpenSettings() {
    HWND owner = ui::Window() ? ui::Window() : g_main;
    if (!owner) return;
    g_autostart = autostart::Query();
    settings_ui::Open(owner);
}

void ShowFirstRun() {
    if (!g_main) return;
    firstrun::Show(ui::Window() ? ui::Window() : g_main);
}

void RefreshIcons() {
    appicon::Build();
    HICON big = appicon::Big();
    HICON small = appicon::Small();
    if (!big || !small) {
        HINSTANCE inst = GetModuleHandleW(nullptr);
        if (!big) big = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
        if (!small) small = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 16, 16, 0);
    }
    g_iconBig = big;
    g_iconSmall = small;
    // 本进程所有窗口的标题栏图标一起更新
    EnumWindows([](HWND h, LPARAM) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId()) appicon::ApplyToWindow(h);
        return TRUE;
    }, 0);
    TrayRefreshIcon();
    ui::RefreshFrameTheme();   // 标题栏/边框颜色也要立刻跟上
}

void ApplySettings() {
    ApplyRuntimeSettings();
    ui::Relayout();
    ui::Repaint();
}

void RequestQuit() {
    if (HWND w = ui::Window()) SaveWindowPos(w);
    if (g_main) DestroyWindow(g_main);
}

void OnInputHooksLost() {}

} // namespace app

// ---------------------------------------------------------------------------

static LRESULT CALLBACK FrameWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

static void RegisterFrameClass(HINSTANCE inst) {
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = FrameWndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"MKStat_FrameWnd";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = g_iconBig;
    wc.hIconSm = g_iconSmall;
    RegisterClassExW(&wc);
}

static LRESULT CALLBACK FrameWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_COMMAND: {
            switch (LOWORD(wParam)) {
                case ID_SHOW: app::ShowMainWindow(); return 0;
                case ID_RESET_PAGE: ui::ResetFirstPage(); app::ShowMainWindow(); return 0;
                case ID_CENTER: ui::CenterOnScreen(); app::ShowMainWindow(); return 0;
                case ID_SETTINGS: app::OpenSettings(); return 0;
    case ID_ABOUT: about_ui::Open(ui::Window() ? ui::Window() : g_main); return 0;
                case ID_FIRSTRUN: app::ShowFirstRun(); return 0;
                case ID_PAUSE: {
                    bool p = !input::Paused();
                    input::SetPaused(p);
                    SaveSettings();
                    UpdateTrayTip();
                    return 0;
                }
                case ID_AUTOSTART: app::ToggleAutostart(); return 0;
                case ID_QUIT: app::RequestQuit(); return 0;
                default: break;
            }
            break;
        }

        case WM_APP_TRAY: {
            UINT evt = LOWORD(lParam);
            switch (evt) {
                case NIN_SELECT:
                case NIN_KEYSELECT:
                case WM_LBUTTONUP:
                case WM_LBUTTONDBLCLK:
                    app::ShowMainWindow();
                    return 0;
                case WM_RBUTTONUP:
                case WM_CONTEXTMENU:
                    ShowTrayMenu();
                    return 0;
                default:
                    return 0;
            }
        }
        case WM_TIMER:
            if (wParam == 2) {
                store::OnTimer();
                cursorstore::OnTimer();
                input::DrainCursorPoints();
                static int tipTick = 0;
                if (++tipTick >= 30) {
                    tipTick = 0;
                    UpdateTrayTip();
                }
            }
            return 0;
        case WM_APP_SHOW:
            app::ShowMainWindow();
            return 0;
        case WM_APP_DEV_CHANGE: {
            // 设备热插拔：在主线程做枚举（不在输入线程里做，避免卡住低层钩子）
            static uint64_t lastDevScan = 0;
            uint64_t nowDev = NowMs();
            if (nowDev - lastDevScan > 1000) {
                lastDevScan = nowDev;
                devices::Refresh();
            }
            return 0;
        }
        case WM_ENDSESSION:
            if (wParam) {
                store::SaveAll();
                cursorstore::SaveAll();
            }
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, 2);
            TrayRemove();
            store::SaveAll();
            cursorstore::SaveAll();
            input::Uninstall();
            store::Shutdown();
            cursorstore::Shutdown();
            PostQuitMessage(0);
            return 0;
        default:
            if (msg == g_msgTaskbarCreated && g_msgTaskbarCreated != 0) {
                g_trayAdded = false;
                TrayAdd();
                return 0;
            }
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmdLine, int) {
    // 单实例
    g_mutex = CreateMutexW(nullptr, TRUE, APP_MUTEX);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(APP_CLASS_MAIN, nullptr);
        if (existing) {
            PostMessageW(existing, WM_APP_SHOW, 0, 0);
            ShowWindow(existing, SW_SHOW);
        }
        return 0;
    }

    bool startHidden = cmdLine && wcsstr(cmdLine, L"/autostart") != nullptr;

    // 1ms 定时器精度：界面刷新要稳定到 60fps
    timeBeginPeriod(1);

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    LoadSettings();
    panelayout::Load();
    theme::SetPalette(PaletteFromSettings());
    theme::LoadHeatGradient();
    devices::Init();
    store::Init();
    cursorstore::Init();
    rules::Load();

    // 高优先级
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);

    input::Configure();

    ui::RegisterClass(inst);
    calendar::RegisterClass(inst);
    settings_ui::RegisterClass(inst);
    about_ui::RegisterClass(inst);
    rulesui::RegisterClass(inst);
    layoutui::RegisterClass(inst);
    devpicker::RegisterClass(inst);
    appearance::RegisterClass(inst);
    heatgrad::RegisterClass(inst);
    firstrun::RegisterClass(inst);
    RegisterFrameClass(inst);

    // 隐藏的消息窗口
    g_main = CreateWindowExW(WS_EX_TOOLWINDOW, L"MKStat_FrameWnd", APP_NAME, WS_POPUP, 0, 0, 1, 1,
                             nullptr, nullptr, inst, nullptr);
    if (!g_main) return 1;
    devices::SetNotifyWindow(g_main);

    if (!ui::Create(inst)) return 1;
    cursorstore::SetNotifyWindow(ui::Window());

    if (!input::Install()) LogLine(L"输入钩子安装失败");

    app::RefreshIcons();   // 按当前配色生成图标（托盘/任务栏跟随主题）

    g_autostart = autostart::Query();
    if (!g_autostart && g_cfg.autoInstallTask) {
        // 首次运行时自动注册登录时以最高权限启动的任务计划
        if (autostart::Enable()) {
            g_autostart = true;
            LogLine(L"autostart task installed on startup");
        }
    }

    SetTimer(g_main, 2, 1000, nullptr);
    TrayAdd();

    if (!startHidden) ui::ShowWindow_(true);
    if (!g_cfg.firstRunDone && !startHidden) {
        firstrun::SetOnClosed([] {
            HWND ow = ui::Window() ? ui::Window() : app::MainWindow();
            about_ui::Open(ow);
        });
        firstrun::Show(ui::Window());
        g_cfg.firstRunDone = 1;
        SaveSettings();
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    store::SaveAll();
    appicon::Destroy();
    timeEndPeriod(1);
    if (g_mutex) CloseHandle(g_mutex);
    return 0;
}
