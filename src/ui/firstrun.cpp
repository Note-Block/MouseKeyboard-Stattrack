#include "ui/firstrun.h"

#include "app/app.h"
#include "ui/theme.h"
#include "ui/appicon.h"
#include "core/util.h"

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

constexpr DWORD kWinStyle = WS_POPUP | WS_THICKFRAME;   // 带边框才有系统阴影

namespace firstrun {
namespace {

HWND  g_hwnd = nullptr;
HWND  g_owner = nullptr;
void (*g_onClosed)() = nullptr;
// 关闭模态窗口时把激活状态还给 owner：
// 只 EnableWindow(owner, TRUE) 不会激活它，销毁后焦点会掉到别的进程（比如资源管理器）
static void RestoreOwner() {
    if (!g_owner) return;
    EnableWindow(g_owner, TRUE);
    if (IsWindowVisible(g_owner)) SetForegroundWindow(g_owner);
}
Fonts g_fonts;
int   g_dpi = 96;
double g_s = 1.0;
int   g_W = 620, g_H = 430;
RECT  g_btnSettings = {}, g_btnOk = {}, g_textArea = {};

int S(int v) { return (int)lround(v * g_s); }

void Layout() {
    int pad = S(24);
    g_W = S(620);
    g_H = S(430);
    g_textArea = {pad, S(24), g_W - pad, g_H - S(80)};
    int bw = S(96);
    int bh = S(34);
    g_btnOk = {g_W - pad - bw, g_H - pad - bh, g_W - pad, g_H - pad};
    g_btnSettings = {g_btnOk.left - S(12) - bw, g_btnOk.top, g_btnOk.left - S(12), g_btnOk.bottom};
    RECT orc = {}, work = {};
    GetWindowRect(g_owner ? g_owner : GetForegroundWindow(), &orc);
    HMONITOR mon = MonitorFromRect(&orc, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    work = mi.rcWork;
    const SIZE outer = OuterSizeForClient(g_W, g_H, kWinStyle, g_dpi);
    const int ow = outer.cx, oh = outer.cy;
    int x = orc.left + ((orc.right - orc.left) - ow) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - oh) / 2;
    x = std::clamp<int>(x, (int)work.left + 8,
                        std::max<int>((int)work.left + 8, (int)work.right - ow - 8));
    y = std::clamp<int>(y, (int)work.top + 8,
                        std::max<int>((int)work.top + 8, (int)work.bottom - oh - 8));
    SetWindowPos(g_hwnd, HWND_TOP, x, y, ow, oh, SWP_NOACTIVATE);
}

void PaintAll(HDC dc) {
    FillRectC(dc, {0, 0, g_W, g_H}, theme::Bg);
    FrameRectC(dc, {0, 0, g_W, g_H}, theme::Border, 1);

    const wchar_t* body =
        L"欢迎使用此项目。\n"
        L"此项目为 键盘 鼠标 按键与移动光标统计工具。\n"
        L"记录每一次按键、鼠标点击与光标移动距离，生成热力图，支持日历。\n"
        L"\n"
        L"首次运行注意事项：\n"
        L"\n"
        L"鼠标移动需要精确的 DPI 值以计算，因此需要你手动输入一次！\n"
        L"但如果不设置或不知道自己的鼠标DPI，则移动计算将不准确。\n"
        L"\n"
        L"如果有数位板，还可以在设置中单独标记，并测量填入数位板有效范围的尺寸以精确跟踪笔的运动距离。\n"
        L"但在未标注前，所有设备都按鼠标计算。";

    HGDIOBJ old = SelectObject(dc, g_fonts.body);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, theme::Text);
    RECT tr = g_textArea;
    DrawTextW(dc, body, -1, &tr, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);

    auto drawBtn = [&](const RECT& rc, const wchar_t* text, bool primary) {
        FillRectC(dc, rc, primary ? theme::Hot : theme::Bg);
        FrameRectC(dc, rc, primary ? theme::OnFill(theme::Hot) : theme::Border, 1);
        DrawTextC(dc, text, rc, g_fonts.body, primary ? theme::OnFill(theme::Hot) : theme::Text);
    };
    drawBtn(g_btnSettings, L"设置", false);
    drawBtn(g_btnOk, L"OK", true);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_NCHITTEST:
            // 只取系统阴影与边框，不允许拖动边框改变大小
            return HTCLIENT;
        case WM_CREATE: {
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
            CreateFonts(g_fonts, g_dpi);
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
        case WM_LBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_btnSettings, pt)) {
                RestoreOwner();
                 DestroyWindow(hwnd);
                app::OpenSettings();
                return 0;
            }
            if (PtInRect(&g_btnOk, pt)) {
                RestoreOwner();
                 DestroyWindow(hwnd);
                return 0;
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE || wParam == VK_RETURN) {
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
            if (g_owner) EnableWindow(g_owner, TRUE);
            g_hwnd = nullptr;
            if (g_onClosed) {
                auto cb = g_onClosed;
                g_onClosed = nullptr;
                cb();
            }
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
    wc.lpszClassName = L"MKStat_FirstRun";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
}

void Show(HWND owner) {
    if (g_hwnd) {
        SetForegroundWindow(g_hwnd);
        return;
    }
    g_owner = owner;
    g_hwnd = CreateWindowExW(0, L"MKStat_FirstRun", L"首次运行",
                             kWinStyle, 0, 0, 620, 430, owner, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    if (!g_hwnd) return;
    appicon::ApplyToWindow(g_hwnd);
    Layout();
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    EnableWindow(owner, FALSE);
    {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(g_hwnd, 20, &dark, sizeof(dark));
        COLORREF bc = theme::Primary;
        DwmSetWindowAttribute(g_hwnd, 34, &bc, sizeof(bc));
        COLORREF capc = theme::Bg;
        DwmSetWindowAttribute(g_hwnd, 35, &capc, sizeof(capc));
        COLORREF txtc = theme::Text;
        DwmSetWindowAttribute(g_hwnd, 36, &txtc, sizeof(txtc));
    }
    SetForegroundWindow(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

bool IsOpen() { return g_hwnd != nullptr; }

void SetOnClosed(void (*cb)()) { g_onClosed = cb; }

} // namespace firstrun
