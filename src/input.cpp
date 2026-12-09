#include "input.h"
#include "config.h"
#include "store.h"
#include "util.h"

#include <cwctype>
#include <mutex>

namespace input {
namespace {

// ---- 参数（主线程可能改，钩子线程读） ----
std::atomic<int>    g_dpi{800};
std::atomic<double> g_tabWmm{250.0};
std::atomic<double> g_tabHmm{150.0};
std::atomic<int>    g_cfgMode{0};
std::atomic<int>    g_mapW{2560};
std::atomic<int>    g_mapH{1440};
std::atomic<bool>   g_paused{false};

// ---- 设备识别 ----
std::atomic<uint64_t> g_lastTabletRaw{0};  // 最近一次来自笔设备的原始输入时刻
std::atomic<int>      g_activeMode{0};     // 0 鼠标 1 数位板
std::wstring          g_tabletName;        // 受 g_devMutex 保护
std::mutex            g_devMutex;
std::unordered_set<HANDLE> g_penDevices;
std::atomic<int>      g_penCount{0};

// ---- 钩子/线程 ----
HHOOK  g_hKb = nullptr;
HHOOK  g_hMs = nullptr;
HWND   g_hRaw = nullptr;
HANDLE g_hThread = nullptr;
HANDLE g_hReady = nullptr;
DWORD  g_hookThreadId = 0;
std::atomic<bool> g_hooksOK{false};
std::atomic<bool> g_quit{false};

// ---- 钩子内部状态（只在钩子线程访问） ----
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

bool TabletModeActive() {
    int cfg = g_cfgMode.load(std::memory_order_relaxed);
    if (cfg == 1) return false;
    if (cfg == 2) return true;
    uint64_t last = g_lastTabletRaw.load(std::memory_order_relaxed);
    if (last == 0) return false;
    return (NowMs() - last) < 2000;
}

// 扫描原始输入设备，标记笔类设备
void ScanDevices() {
    std::vector<RAWINPUTDEVICELIST> list;
    UINT n = 0;
    if (GetRawInputDeviceList(nullptr, &n, sizeof(RAWINPUTDEVICELIST)) != 0 || n == 0) return;
    list.resize(n);
    n = (UINT)list.size();
    UINT got = GetRawInputDeviceList(list.data(), &n, sizeof(RAWINPUTDEVICELIST));
    if (got == (UINT)-1) return;

    std::unordered_set<HANDLE> pens;
    std::wstring penName;
    std::wstring penNames;
    for (UINT i = 0; i < got; ++i) {
        HANDLE dev = list[i].hDevice;
        bool isPen = false;
        if (list[i].dwType == RIM_TYPEHID) {
            RID_DEVICE_INFO di = {};
            di.cbSize = sizeof(di);
            UINT sz = sizeof(di);
            if (GetRawInputDeviceInfoW(dev, RIDI_DEVICEINFO, &di, &sz) != (UINT)-1 &&
                di.dwType == RIM_TYPEHID) {
                USHORT page = di.hid.usUsagePage;
                USHORT usage = di.hid.usUsage;
                // 0x0D: Digitizer；0x01 数字化仪、0x02 笔、0x03 光笔
                if (page == 0x0D && (usage == 0x01 || usage == 0x02 || usage == 0x03)) isPen = true;
            }
        }
        wchar_t name[512] = {};
        UINT nameSz = sizeof(name);
        if (GetRawInputDeviceInfoW(dev, RIDI_DEVICENAME, name, &nameSz) == (UINT)-1) name[0] = 0;
        std::wstring low = name;
        for (auto& ch : low) ch = towlower(ch);
        if (low.find(L"wacom") != std::wstring::npos || low.find(L"pen") != std::wstring::npos ||
            low.find(L"digitizer") != std::wstring::npos || low.find(L"stylus") != std::wstring::npos ||
            low.find(L"056a") != std::wstring::npos) {
            if (list[i].dwType == RIM_TYPEHID || list[i].dwType == RIM_TYPEMOUSE) isPen = true;
        }
        if (isPen) {
            pens.insert(dev);
            if (penName.empty() && name[0]) penName = name;
            if (penNames.size() < 300 && name[0]) {
                if (!penNames.empty()) penNames += L" | ";
                penNames += name;
            }
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_devMutex);
        g_penDevices = pens;
        if (!penName.empty()) g_tabletName = penName;
    }
    g_penCount.store((int)pens.size(), std::memory_order_relaxed);
    LogLine(L"raw devices: %u total, %d pen-like: %ls", got, (int)pens.size(), penNames.c_str());
}

bool IsPenDevice(HANDLE dev) {
    std::lock_guard<std::mutex> lk(g_devMutex);
    return g_penDevices.count(dev) != 0;
}

void RegisterRawDevices(HWND target) {
    RAWINPUTDEVICE rid[3] = {};
    rid[0].usUsagePage = 0x01; rid[0].usUsage = 0x02; // Mouse
    rid[0].dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY; rid[0].hwndTarget = target;
    rid[1].usUsagePage = 0x0D; rid[1].usUsage = 0x02; // Pen
    rid[1].dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY; rid[1].hwndTarget = target;
    rid[2].usUsagePage = 0x0D; rid[2].usUsage = 0x01; // Digitizer
    rid[2].dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY; rid[2].hwndTarget = target;
    if (!RegisterRawInputDevices(rid, 3, sizeof(RAWINPUTDEVICE))) {
        // 逐项重试，允许部分成功（笔设备可能被系统占用）
        for (int i = 0; i < 3; ++i) {
            BOOL ok = RegisterRawInputDevices(&rid[i], 1, sizeof(RAWINPUTDEVICE));
            if (!ok) LogLine(L"raw input register failed idx=%d err=%lu", i, GetLastError());
        }
    }
}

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
                if (g_haveLastPt) {
                    double dx = (double)(p.x - g_lastPt.x);
                    double dy = (double)(p.y - g_lastPt.y);
                    if (dx != 0.0 || dy != 0.0) {
                        bool injected = (ms->flags & LLMHF_INJECTED) != 0;
                        bool tablet = TabletModeActive();
                        // 笔的移动会被系统标记为注入事件；在“自动识别”且系统里确实有笔设备时，
                        // 注入的鼠标移动按数位板换算，避免笔移动被算成鼠标。
                        if (!tablet && g_cfgMode.load(std::memory_order_relaxed) == 0 &&
                            injected && g_penCount.load(std::memory_order_relaxed) > 0) {
                            tablet = true;
                        }
                        g_activeMode.store(tablet ? 1 : 0, std::memory_order_relaxed);
                        double meters = 0.0;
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
                        // 过滤明显异常（切换分辨率/远程桌面造成的跳变）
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
                // 滚轮增量在 mouseData 的高字节；个别驱动放在低字，做一次兜底
                int delta = (int)(short)HIWORD(ms->mouseData);
                if (delta == 0) delta = (int)(short)LOWORD(ms->mouseData);
                g_wheelAcc += delta;
                // 单次事件最多折算 20 格，避免异常数据（如 0x8000）造成爆发计数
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
    // 重置移动基准，避免重载钩子后出现一次大跳变
    g_haveLastPt = false;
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
                    if (ri->header.dwType == RIM_TYPEHID || IsPenDevice(ri->header.hDevice)) {
                        g_lastTabletRaw.store(NowMs(), std::memory_order_relaxed);
                    }
                }
            }
            break;
        }
        case WM_INPUT_DEVICE_CHANGE: {
            static uint64_t lastScan = 0;
            uint64_t now = NowMs();
            if (now - lastScan > 2000) {
                lastScan = now;
                ScanDevices();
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
        ScanDevices();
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
    g_mapW.store(std::max(1L, mr.right - mr.left), std::memory_order_relaxed);
    g_mapH.store(std::max(1L, mr.bottom - mr.top), std::memory_order_relaxed);
    g_paused.store(g_cfg.paused != 0, std::memory_order_relaxed);
    g_haveLastPt = false;
    LogLine(L"configure: dpi=%d tablet=%.0fx%.0fmm mode=%d map=%dx%d paused=%d", g_cfg.dpi,
            g_cfg.tabletWmm, g_cfg.tabletHmm, g_cfg.deviceMode, g_mapW.load(), g_mapH.load(),
            g_cfg.paused);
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
    s.activeMode = (s.configuredMode == 1) ? 0 : (s.configuredMode == 2 ? 1 : g_activeMode.load());
    s.hooksOK = g_hooksOK.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(g_devMutex);
        s.tabletName = g_tabletName;
    }
    return s;
}

} // namespace input
