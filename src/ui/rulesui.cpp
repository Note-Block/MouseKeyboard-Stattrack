#include "ui/rulesui.h"

#include "core/rules.h"
#include "core/util.h"
#include "ui/theme.h"
#include "ui/appicon.h"

#include <commdlg.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "comdlg32.lib")

namespace rulesui {
namespace {

constexpr int kMaxRules = 32;
constexpr int kMaxSlots = 5;   // 每行最多显示：4 个已绑定 + 1 个空位

HWND   g_hwnd = nullptr;
HWND   g_owner = nullptr;
HINSTANCE g_inst = nullptr;
Fonts  g_fonts;
int    g_dpi = 96;
double g_s = 1.0;
int    g_W = 900, g_H = 600;
HBRUSH g_editBrush = nullptr;
int    g_hover = -1;
int    g_captureRow = -1;   // 正在等待按键绑定（绝对行号）
int    g_scroll = 0;        // 首个可见行

std::vector<rules::Rule> g_edit;
std::vector<HWND> g_noteEdits;

RECT g_btnAdd = {}, g_btnSave = {}, g_btnCancel = {};
int  g_top = 0, g_bottom = 0, g_rowH = 0, g_visible = 0;

struct RowRects {
    RECT note = {}, path = {}, click = {}, move = {}, keys = {}, del = {};
    std::vector<RECT> slots;
};
std::vector<RowRects> g_rows;   // 只含可见行

int S(int v) { return (int)lround(v * g_s); }

void DrawSmall(HDC dc, int x, int y, const std::wstring& s, COLORREF c = theme::TextFaint) {
    RECT r = {x, y, x + S(720), y + S(20)};
    DrawTextLeft(dc, s, r, g_fonts.tiny, c);
}

void RestoreOwner() {
    if (!g_owner) return;
    EnableWindow(g_owner, TRUE);
    if (IsWindowVisible(g_owner)) SetForegroundWindow(g_owner);
}

std::wstring GetEditText(HWND h) {
    if (!h) return L"";
    int n = GetWindowTextLengthW(h);
    if (n <= 0) return L"";
    std::wstring s((size_t)n + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize((size_t)n);
    return s;
}

void DestroyNotes() {
    for (HWND h : g_noteEdits)
        if (h) DestroyWindow(h);
    g_noteEdits.clear();
}

void CommitNotes() {
    for (size_t i = 0; i < g_noteEdits.size(); ++i) {
        const int row = g_scroll + (int)i;
        if (row >= 0 && row < (int)g_edit.size()) g_edit[row].note = GetEditText(g_noteEdits[i]);
    }
}

void Layout() {
    const int pad = S(20);
    g_rowH = S(44);
    g_top = S(124);
    g_bottom = g_H - S(92);
    g_visible = std::max(1, (g_bottom - g_top) / g_rowH);

    g_rows.clear();
    for (int i = 0; i < g_visible; ++i) {
        const int row = g_scroll + i;
        if (row >= (int)g_edit.size()) break;
        RowRects r;
        const int y = g_top + i * g_rowH;
        r.note = {pad, y + S(8), pad + S(110), y + S(36)};
        r.path = {pad + S(120), y, pad + S(420), y + g_rowH};
        r.click = {pad + S(430), y + S(11), pad + S(452), y + S(33)};
        r.move = {pad + S(470), y + S(11), pad + S(492), y + S(33)};
        r.keys = {pad + S(510), y + S(11), pad + S(532), y + S(33)};
        const int bound = (int)std::min<size_t>(g_edit[row].clickKeys.size(),
                                                (size_t)(kMaxSlots - 1));
        const int slotCount = std::min(bound + 1, kMaxSlots);
        for (int j = 0; j < slotCount; ++j) {
            const int x = pad + S(560) + j * S(36);
            r.slots.push_back({x, y + S(7), x + S(32), y + S(37)});
        }
        r.del = {pad + S(750), y + S(9), pad + S(832), y + S(35)};
        g_rows.push_back(r);
    }

    g_btnAdd = {pad, g_H - pad - S(34), pad + S(140), g_H - pad};
    g_btnSave = {g_W - pad - S(212), g_H - pad - S(34), g_W - pad - S(112), g_H - pad};
    g_btnCancel = {g_W - pad - S(100), g_btnSave.top, g_W - pad, g_btnSave.bottom};
}

void CreateNotes() {
    DestroyNotes();
    for (size_t i = 0; i < g_rows.size(); ++i) {
        const int row = g_scroll + (int)i;
        const RECT& rc = g_rows[i].note;
        HWND h = CreateWindowExW(0, L"EDIT", g_edit[row].note.c_str(),
                                 WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                 rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, g_hwnd,
                                 nullptr, g_inst, nullptr);
        if (h) {
            SendMessageW(h, WM_SETFONT, (WPARAM)g_fonts.body, TRUE);
            g_noteEdits.push_back(h);
        }
    }
}

void ResetScroll() {
    CommitNotes();
    const int maxScroll = std::max(0, (int)g_edit.size() - g_visible);
    g_scroll = std::clamp(g_scroll, 0, maxScroll);
    Layout();
    CreateNotes();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void AddRuleFromPicker() {
    if ((int)g_edit.size() >= kMaxRules) return;
    wchar_t file[1024] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"程序 (*.exe)\0*.exe\0所有文件\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = (DWORD)(sizeof(file) / sizeof(file[0]));
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    CommitNotes();
    rules::Rule r;
    r.path = file;
    r.move = true;
    r.click = true;
    r.keys = true;
    g_edit.push_back(r);
    g_captureRow = -1;
    // 滚到最后
    Layout();
    g_scroll = std::max(0, (int)g_edit.size() - g_visible);
    ResetScroll();
    SetFocus(g_hwnd);
}

void PaintAll(HDC dc) {
    FillRectC(dc, {0, 0, g_W, g_H}, theme::Bg);

    DrawTextLeft(dc, L"名单", {S(20), S(14), g_W - S(20), S(52)}, g_fonts.title, theme::Text);
    if (g_captureRow >= 0) {
        DrawTextLeft(dc, L"按下一个按键以绑定，按 ESC 取消",
                     {S(20), S(54), g_W - S(20), S(80)}, g_fonts.body, theme::Hot);
    } else {
        DrawSmall(dc, S(20), S(54), L"当下面的程序作为焦点时，为其设置高级记录设置", theme::TextFaint);
    }

    HLineC(dc, S(20), g_W - S(20), S(90), theme::Mix(theme::Bg, theme::Border, 0.35));

    // 表头
    const int pad = S(20);
    DrawSmall(dc, pad, S(100), L"备注", theme::TextDim);
    DrawSmall(dc, pad + S(120), S(100), L"程序位置", theme::TextDim);
    DrawSmall(dc, pad + S(430), S(100), L"点击", theme::TextDim);
    DrawSmall(dc, pad + S(470), S(100), L"移动", theme::TextDim);
    DrawSmall(dc, pad + S(510), S(100), L"按键", theme::TextDim);
    DrawSmall(dc, pad + S(560), S(100), L"将按键记录为点击", theme::TextDim);
    DrawSmall(dc, pad + S(750), S(100), L"删除此程序", theme::TextDim);

    for (size_t i = 0; i < g_rows.size(); ++i) {
        const int row = g_scroll + (int)i;
        const RowRects& r = g_rows[i];
        const rules::Rule& rule = g_edit[row];
        const bool rowHot = (g_hover == 400 + row);

        if (rowHot) FillRectC(dc, {S(14), r.path.top, g_W - S(14), r.path.bottom},
                              theme::Mix(theme::Bg, theme::Text, 0.05));

        DrawTextLeft(dc, rule.path, {r.path.left, r.path.top, r.path.right, r.path.bottom},
                     g_fonts.body, theme::Text);

        auto drawBox = [&](const RECT& rc, bool on) {
            FillRectC(dc, rc, on ? theme::Hot : theme::Bg);
            FrameRectC(dc, rc, on ? theme::OnFill(theme::Hot) : theme::Border, 1);
        };
        drawBox(r.click, rule.click);
        drawBox(r.move, rule.move);
        drawBox(r.keys, rule.keys);

        for (size_t j = 0; j < r.slots.size(); ++j) {
            const RECT& rc = r.slots[j];
            const bool bound = j < rule.clickKeys.size() && j < (size_t)(kMaxSlots - 1);
            const bool captureHere = (g_captureRow == row) && (j >= rule.clickKeys.size());
            if (bound) {
                FillRectC(dc, rc, theme::Mix(theme::Bg, theme::Text, 0.12));
                FrameRectC(dc, rc, theme::Border, 1);
                DrawTextC(dc, rule.clickKeys[j], rc, g_fonts.tiny, theme::Text,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            } else if (captureHere) {
                FillRectC(dc, rc, theme::Mix(theme::Hot, theme::Bg, 0.55));
                FrameRectC(dc, rc, theme::Hot, 2);
                DrawTextC(dc, L"…", rc, g_fonts.body, theme::OnFill(theme::Hot),
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            } else {
                FrameRectC(dc, rc, theme::Mix(theme::Border, theme::Bg, 0.45), 1);
                DrawTextC(dc, L"+", rc, g_fonts.tiny, theme::TextFaint,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }

        FillRectC(dc, r.del, g_hover == 200 + row ? theme::Mix(theme::Bg, theme::Text, 0.14)
                                                  : theme::Bg);
        FrameRectC(dc, r.del, theme::Border, 1);
        DrawTextC(dc, L"×", r.del, g_fonts.body, theme::Text,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    if (g_edit.empty()) {
        DrawSmall(dc, S(20), S(140), L"名单为空。点下方「添加程序」选择要特殊处理的 exe。",
                  theme::TextFaint);
    }

    // 滚动条
    if ((int)g_edit.size() > g_visible) {
        const int barX = g_W - S(10);
        const int barTop = g_top, barH = g_bottom - g_top;
        FillRectC(dc, {barX, barTop, barX + S(6), barTop + barH},
                  theme::Mix(theme::Bg, theme::Border, 0.3));
        const int thumbH = std::max(S(24), barH * g_visible / (int)g_edit.size());
        const int maxScroll = (int)g_edit.size() - g_visible;
        const int thumbY = barTop + (barH - thumbH) * g_scroll / std::max(1, maxScroll);
        FillRectC(dc, {barX, thumbY, barX + S(6), thumbY + thumbH}, theme::Border);
    }

    auto btn = [&](const RECT& rc, const wchar_t* text, bool primary, bool hover) {
        COLORREF fill = primary ? theme::Hot : theme::Bg;
        if (hover) fill = theme::Mix(fill, primary ? theme::OnFill(theme::Hot) : theme::Text, 0.14);
        FillRectC(dc, rc, fill);
        FrameRectC(dc, rc, primary ? theme::OnFill(theme::Hot) : theme::Border, 1);
        DrawTextC(dc, text, rc, g_fonts.body, primary ? theme::OnFill(theme::Hot) : theme::Text,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    };
    btn(g_btnAdd, L"添加程序", false, g_hover == 1);
    btn(g_btnSave, L"保存", true, g_hover == 2);
    btn(g_btnCancel, L"取消", false, g_hover == 3);
}

// 1 添加 / 2 保存 / 3 取消 / 200+row 删除 / 300+row*4+col 勾选 / 400+row 行 / 500+row*8+slot 键位
int HitTest(POINT pt) {
    if (PtInRect(&g_btnAdd, pt)) return 1;
    if (PtInRect(&g_btnSave, pt)) return 2;
    if (PtInRect(&g_btnCancel, pt)) return 3;
    for (size_t i = 0; i < g_rows.size(); ++i) {
        const int row = g_scroll + (int)i;
        const RowRects& r = g_rows[i];
        if (PtInRect(&r.del, pt)) return 200 + row;
        if (PtInRect(&r.click, pt)) return 300 + row * 4 + 0;
        if (PtInRect(&r.move, pt)) return 300 + row * 4 + 1;
        if (PtInRect(&r.keys, pt)) return 300 + row * 4 + 2;
        if (PtInRect(&r.note, pt) || PtInRect(&r.path, pt)) return 400 + row;
        for (size_t j = 0; j < r.slots.size(); ++j) {
            if (PtInRect(&r.slots[j], pt)) return 500 + row * 8 + (int)j;
        }
    }
    return -1;
}

void SaveAndClose() {
    CommitNotes();
    g_captureRow = -1;
    rules::List() = g_edit;
    rules::Save();
    RestoreOwner();
    DestroyWindow(g_hwnd);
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
            g_W = S(900);
            g_H = S(600);
            RECT rc = {0, 0, g_W, g_H};
            AdjustWindowRectExForDpi(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0, g_dpi);
            SetWindowPos(hwnd, HWND_TOP, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                         SWP_NOMOVE | SWP_NOACTIVATE);
            CreateFonts(g_fonts, g_dpi);
            g_editBrush = CreateSolidBrush(theme::PanelBg);
            g_edit = rules::List();
            g_scroll = 0;
            Layout();
            CreateNotes();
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
            SetBkColor(dc, RGB(0x22, 0x24, 0x31));
            SetTextColor(dc, theme::Text);
            return (LRESULT)g_editBrush;
        }
        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            const int steps = -delta / WHEEL_DELTA;
            if (steps != 0 && (int)g_edit.size() > g_visible) {
                CommitNotes();
                const int maxScroll = (int)g_edit.size() - g_visible;
                g_scroll = std::clamp(g_scroll + steps, 0, maxScroll);
                Layout();
                CreateNotes();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            int h = HitTest(pt);
            if (h != g_hover) {
                g_hover = h;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, h >= 0 ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const int hit = HitTest(pt);
            if (hit == 1) { AddRuleFromPicker(); return 0; }
            if (hit == 2) { SaveAndClose(); return 0; }
            if (hit == 3) {
                RestoreOwner();
                DestroyWindow(hwnd);
                return 0;
            }
            if (hit >= 200 && hit < 300) {
                const int row = hit - 200;
                if (row >= 0 && row < (int)g_edit.size()) {
                    CommitNotes();
                    g_edit.erase(g_edit.begin() + row);
                    g_captureRow = -1;
                    ResetScroll();
                }
                return 0;
            }
            if (hit >= 300 && hit < 400) {
                const int row = (hit - 300) / 4;
                const int col = (hit - 300) % 4;
                if (row >= 0 && row < (int)g_edit.size()) {
                    if (col == 0) g_edit[row].click = !g_edit[row].click;
                    else if (col == 1) g_edit[row].move = !g_edit[row].move;
                    else if (col == 2) g_edit[row].keys = !g_edit[row].keys;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (hit >= 500 && hit < 500 + kMaxRules * 8) {
                const int row = (hit - 500) / 8;
                const int slot = (hit - 500) % 8;
                if (row >= 0 && row < (int)g_edit.size()) {
                    auto& keys = g_edit[row].clickKeys;
                    if (slot < (int)keys.size()) {
                        keys.erase(keys.begin() + slot);
                        g_captureRow = -1;
                    } else {
                        g_captureRow = row;
                        SetFocus(hwnd);
                    }
                    Layout();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (g_captureRow >= 0) {
                g_captureRow = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_KEYDOWN: {
            if (g_captureRow >= 0) {
                if (wParam == VK_ESCAPE) {
                    g_captureRow = -1;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                const std::wstring name = rules::KeyName((unsigned)wParam);
                if (!name.empty() && g_captureRow < (int)g_edit.size()) {
                    auto& keys = g_edit[g_captureRow].clickKeys;
                    if (std::find(keys.begin(), keys.end(), name) == keys.end())
                        keys.push_back(name);
                    g_captureRow = -1;
                    Layout();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            RestoreOwner();
            DestroyWindow(g_hwnd);
            return 0;
        case WM_DESTROY:
            DestroyNotes();
            DestroyFonts(g_fonts);
            if (g_editBrush) { DeleteObject(g_editBrush); g_editBrush = nullptr; }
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
    wc.lpszClassName = L"MKStat_Rules";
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
    g_hwnd = CreateWindowExW(0, L"MKStat_Rules", L"名单",
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT,
                             S(900), S(600), owner, nullptr, g_inst, nullptr);
    if (!g_hwnd) return;
    appicon::ApplyToWindow(g_hwnd);
    RECT orc = {}, wr = {};
    GetWindowRect(owner, &orc);
    GetWindowRect(g_hwnd, &wr);
    int w = wr.right - wr.left, h = wr.bottom - wr.top;
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;
    SetWindowPos(g_hwnd, HWND_TOP, x, y, w, h, SWP_NOACTIVATE);
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    SetFocus(g_hwnd);
    EnableWindow(owner, FALSE);
}

} // namespace rulesui
