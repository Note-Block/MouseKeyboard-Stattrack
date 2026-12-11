#include "input/input.h"

#include "core/config.h"
#include "input/devices.h"
#include "store/store.h"
#include "core/util.h"

#include <cwctype>
#include <mutex>

namespace input {
namespace {

// ---- 参数 ----
std::atomic<int>    g_dpi{800};
std::atomic<double> g_tabWmm{250.0};
std::atomic<double> g_tabHmm{150.0};
std::atomic<int>    g_cfgMode{0};
std::atomic<int>    g_mapW{2560};
std::atomic<int>    g_mapH{1440};
std::atomic<bool>   g_paused{false};

// ---- 钩子/线程 ----
HHOOK  g_hKb = nullptr;
HHOOK  g_hMs = nullptr;
HWND   g_hRaw = nullptr;
HANDLE g_hThread = nullptr;
HANDLE g_hReady = nullptr;
DWORD  g_hookThreadId = 0;
std::atomic<bool> g_hooksOK{false};
std::atomic<bool> g_quit{false};

// ---- 钩子内部状态 ----
POINT  g_lastPt = {0, 0};
bool   g_haveLastPt = false;
bool   g_keyDown[KEY_SLOTS] = {};
int    g_wheelAcc = 0;

const wchar_t* kRawClass = L"MKStat_RawInputWnd";

void BumpKey(int id) {
    if (id < 0 || id >= KEY_SLOTS) return;
    auto& today = store::LiveToday();
    auto& total = store::LiveTotal();
    today.keys.fetch_add(1, std::memory_order_relaxed);
    total.keys.fetch_add(1, std::memory_order_relaxed);
    today.kc[id].fetch_add(1, std::memory_order_relaxed);
    total.kc[id].fetch_add(1, std::memory_order_relaxed);
}

void BumpClick(int which) { // 0 左 1 右 2 中 3 后退 4 前进
    auto& t = store::LiveToday();
    auto& a = store::LiveTotal();
    switch (which) {
        case 0: t.lb.fetch_add(1); a.lb.fetch_add(1); break;
        case 1: t.rb.fetch_add(1); a.rb.fetch_add(1); break;
        case 2: t.mb.fetch_add(1); a.mb.fetch_add(1); break;
        case 3: t.back.fetch_add(1); a.back.fetch_add(1); break;
        case 4: t.forward.fetch_add(1); a.forward.fetch_add(1); break;
        default: break;
    }
}

void BumpWheel(bool up) {
    auto& t = store::LiveToday();
    auto& a = store::LiveTotal();
    if (up) { t.wUp.fetch_add(1); a.wUp.fetch_add(1); }
    else    { t.wDn.fetch_add(1); a.wDn.fetch_add(1); }
}

void AddDistance(double meters) {
    if (!(meters > 0.0) || !std::isfinite(meters)) return;
    store::LiveToday().moveM.fetch_add(meters, std::memory_order_relaxed);
    store::LiveTotal().moveM.fetch_add(meters, std::memory_order_relaxed);
}

// 低层钩子里的兜底：只有 Raw Input 长时间收不到移动事件时才用
bool RawAlive() { return (NowMs() - devices::LastRawTick()) < 5000; }

// 物理鼠标的移动会同时产生「raw 事件」和「钩子事件」，二者几乎同时到达。
// 只要 80ms 内有过一次成功匹配设备的 raw 事件，就认为这段移动已经由 raw 统计过，
// 钩子不再重复计数；而驱动注入的笔移动（raw 里 hDevice=0，匹配不到设备）不会被误抑制。
bool RawCovered() { return (NowMs() - devices::LastRawTick()) < 80; }

LRESULT CALLBACK LLKeyboard(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && !g_paused.load(std::memory_order_relaxed)) {
        auto* ks = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
        bool injected = (ks->flags & LLKHF_INJECTED) != 0;
        if (!injected) {
            int id = (int)(ks->scanCode & 0xFF) | ((ks->flags & LLKHF_EXTENDED) ? 0x100 : 0);
            // NumLock / Pause / PrintScreen 的扫描码有歧义，按虚拟键兜底
            if (ks->vkCode == VK_PAUSE) id = 0x45;
            else if (ks->vkCode == VK_NUMLOCK) id = 0x145;
            else if (ks->vkCode == VK_SNAPSHOT) id = 0x137;
            if (id > 0 && id < KEY_SLOTS) {
                bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
                bool up = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
                if (down) {
                    if (!g_keyDown[id]) {
                        g_keyDown[id] = true;
                        BumpKey(id);
                    }
                } else if (up) {
                    g_keyDown[id] = false;
                }
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

LRESULT CALLBACK LLMouse(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && !g_paused.load(std::memory_order_relaxed)) {
        auto* ms = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);
        switch (wParam) {
            case WM_MOUSEMOVE: {
                POINT p = ms->pt;
                // 正常情况下距离由 Raw Input 按设备统计；这里只做兜底
                if (!RawCovered() && g_haveLastPt) {
                    double dx = (double)(p.x - g_lastPt.x);
                    double dy = (double)(p.y - g_lastPt.y);
                    if (dx != 0.0 || dy != 0.0) {
                        int mode = g_cfgMode.load(std::memory_order_relaxed);
                        bool tablet = (mode == 2) || (mode == 0 && devices::AnyTabletActive(800));
                        double meters;
                        if (tablet) {
                            int mw = g_mapW.load(std::memory_order_relaxed);
                            int mh = g_mapH.load(std::memory_order_relaxed);
                            if (mw <= 0) mw = 1920;
                            if (mh <= 0) mh = 1080;
                            double mmx = g_tabWmm.load(std::memory_order_relaxed) / (double)mw;
                            double mmy = g_tabHmm.load(std::memory_order_relaxed) / (double)mh;
                            meters = std::hypot(dx * mmx, dy * mmy) / 1000.0;
                        } else {
                            int dpi = g_dpi.load(std::memory_order_relaxed);
                            if (dpi < 10) dpi = 800;
                            meters = std::hypot(dx, dy) / (double)dpi * 0.0254;
                        }
                        if (meters < 50.0) AddDistance(meters);
                    }
                }
                g_lastPt = p;
                g_haveLastPt = true;
                break;
            }
            case WM_LBUTTONDOWN: BumpClick(0); break;
            case WM_RBUTTONDOWN: BumpClick(1); break;
            case WM_MBUTTONDOWN: BumpClick(2); break;
            case WM_XBUTTONDOWN: {
                WORD btn = HIWORD(ms->mouseData);
                if (btn == XBUTTON1) BumpClick(3);
                else if (btn == XBUTTON2) BumpClick(4);
                break;
            }
            case WM_MOUSEWHEEL: {
                int delta = (int)(short)HIWORD(ms->mouseData);
                if (delta == 0) delta = (int)(short)LOWORD(ms->mouseData);
                g_wheelAcc += delta;
                int notches = std::clamp(g_wheelAcc / WHEEL_DELTA, -20, 20);
                if (notches > 0) {
                    for (int i = 0; i < notches; ++i) BumpWheel(true);
                    g_wheelAcc -= notches * WHEEL_DELTA;
                } else if (notches < 0) {
                    for (int i = 0; i < -notches; ++i) BumpWheel(false);
                    g_wheelAcc -= notches * WHEEL_DELTA;
                }
                break;
            }
            default: break;
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

void InstallHooks() {
    if (g_hKb) { UnhookWindowsHookEx(g_hKb); g_hKb = nullptr; }
    if (g_hMs) { UnhookWindowsHookEx(g_hMs); g_hMs = nullptr; }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    g_hKb = SetWindowsHookExW(WH_KEYBOARD_LL, LLKeyboard, inst, 0);
    g_hMs = SetWindowsHookExW(WH_MOUSE_LL, LLMouse, inst, 0);
    g_hooksOK.store(g_hKb && g_hMs, std::memory_order_relaxed);
    LogLine(L"hooks installed kb=%p ms=%p err=%lu", (void*)g_hKb, (void*)g_hMs, GetLastError());
    g_haveLastPt = false;
}

void RegisterRawDevices(HWND target) {
    RAWINPUTDEVICE rid[3] = {};
    rid[0].usUsagePage = 0x01; rid[0].usUsage = 0x02; // Mouse
    rid[1].usUsagePage = 0x0D; rid[1].usUsage = 0x02; // Pen
    rid[2].usUsagePage = 0x0D; rid[2].usUsage = 0x01; // Digitizer
    for (auto& r : rid) {
        r.dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY;
        r.hwndTarget = target;
    }
    if (!RegisterRawInputDevices(rid, 3, sizeof(RAWINPUTDEVICE))) {
        for (int i = 0; i < 3; ++i) {
            if (!RegisterRawInputDevices(&rid[i], 1, sizeof(RAWINPUTDEVICE)))
                LogLine(L"raw input register failed idx=%d err=%lu", i, GetLastError());
        }
    }
}

LRESULT CALLBACK RawWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_INPUT: {
            UINT size = 0;
            GetRawInputData((HRAWINPUT)lParam, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
            if (size > 0 && size <= 4096) {
                BYTE buf[4096];
                UINT rd = size;
                if (GetRawInputData((HRAWINPUT)lParam, RID_INPUT, buf, &rd, sizeof(RAWINPUTHEADER)) ==
                    rd) {
                    auto* ri = reinterpret_cast<RAWINPUT*>(buf);

                    if (ri->header.dwType == RIM_TYPEMOUSE) {
                        devices::HandleRawMouse(ri->header.hDevice, ri->data.mouse.usFlags,
                                                ri->data.mouse.lLastX, ri->data.mouse.lLastY);
                    } else if (ri->header.dwType == RIM_TYPEHID) {
                        devices::HandleRawHid(ri->header.hDevice);
                    }
                }
            }
            break;
        }
        case WM_INPUT_DEVICE_CHANGE: {
            // 绝不能在输入线程里枚举设备：CreateFile 可能阻塞几百毫秒，
            // 那会把低层钩子一起卡住（表现就是鼠标/笔「不跟手」甚至失效）
            static uint64_t lastAsk = 0;
            uint64_t now = NowMs();
            if (now - lastAsk > 3000) {
                lastAsk = now;
                devices::RequestRefresh();
            }
            break;
        }
        case WM_TIMER:
            if (wParam == 1) InstallHooks(); // 每 10 分钟重装一次，保持钩子在链首
            break;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

DWORD WINAPI HookThreadProc(LPVOID) {
    g_hookThreadId = GetCurrentThreadId();
    MSG msg;
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE); // 建立消息队列

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = RawWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kRawClass;
    RegisterClassExW(&wc);
    g_hRaw = CreateWindowExW(WS_EX_TOOLWINDOW, kRawClass, L"", WS_POPUP, -32000, -32000, 1, 1,
                             nullptr, nullptr, wc.hInstance, nullptr);
    if (g_hRaw) {
        RegisterRawDevices(g_hRaw);
        SetTimer(g_hRaw, 1, 10 * 60 * 1000, nullptr);
    } else {
        LogLine(L"raw input window create failed %lu", GetLastError());
    }

    InstallHooks();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    SetEvent(g_hReady);

    while (!g_quit.load(std::memory_order_relaxed)) {
        BOOL r = GetMessageW(&msg, nullptr, 0, 0);
        if (r == 0 || r == -1) break;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_hKb) UnhookWindowsHookEx(g_hKb);
    if (g_hMs) UnhookWindowsHookEx(g_hMs);
    g_hKb = g_hMs = nullptr;
    if (g_hRaw) {
        KillTimer(g_hRaw, 1);
        DestroyWindow(g_hRaw);
        g_hRaw = nullptr;
    }
    return 0;
}

} // namespace

void Configure() {
    g_dpi.store(std::max(10, g_cfg.dpi), std::memory_order_relaxed);
    g_tabWmm.store(g_cfg.tabletWmm > 1 ? g_cfg.tabletWmm : 250.0, std::memory_order_relaxed);
    g_tabHmm.store(g_cfg.tabletHmm > 1 ? g_cfg.tabletHmm : 150.0, std::memory_order_relaxed);
    g_cfgMode.store(std::clamp(g_cfg.deviceMode, 0, 2), std::memory_order_relaxed);
    RECT mr = MapRectForTablet(g_cfg.tabletMap);
    int mw = std::max<int>(1, (int)(mr.right - mr.left));
    int mh = std::max<int>(1, (int)(mr.bottom - mr.top));
    g_mapW.store(mw, std::memory_order_relaxed);
    g_mapH.store(mh, std::memory_order_relaxed);
    devices::SetMapSize(mw, mh);
    g_paused.store(g_cfg.paused != 0, std::memory_order_relaxed);
    g_haveLastPt = false;
    LogLine(L"configure: dpi=%d tablet=%.0fx%.0fmm mode=%d map=%dx%d paused=%d", g_cfg.dpi,
            g_cfg.tabletWmm, g_cfg.tabletHmm, g_cfg.deviceMode, mw, mh, g_cfg.paused);
}

bool Install() {
    if (g_hThread) return g_hooksOK.load();
    g_quit.store(false);
    g_hReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_hThread = CreateThread(nullptr, 0, HookThreadProc, nullptr, 0, nullptr);
    if (!g_hThread) {
        CloseHandle(g_hReady);
        g_hReady = nullptr;
        return false;
    }
    WaitForSingleObject(g_hReady, 5000);
    CloseHandle(g_hReady);
    g_hReady = nullptr;
    return g_hooksOK.load();
}

void Uninstall() {
    if (!g_hThread) return;
    g_quit.store(true);
    PostThreadMessageW(g_hookThreadId, WM_QUIT, 0, 0);
    WaitForSingleObject(g_hThread, 3000);
    CloseHandle(g_hThread);
    g_hThread = nullptr;
}

void SetPaused(bool paused) {
    g_paused.store(paused, std::memory_order_relaxed);
    g_cfg.paused = paused ? 1 : 0;
}

bool Paused() { return g_paused.load(std::memory_order_relaxed); }

DeviceStatus Status() {
    DeviceStatus s;
    s.configuredMode = g_cfgMode.load(std::memory_order_relaxed);
    s.hooksOK = g_hooksOK.load(std::memory_order_relaxed);
    s.rawActive = RawAlive();
    return s;
}

} // namespace input
