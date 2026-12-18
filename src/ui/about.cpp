#include "ui/about.h"

#include "ui/about_icons.h"
#include "ui/theme.h"
#include "ui/appicon.h"
#include "core/util.h"

#include <dwmapi.h>
#include <unknwn.h>
#include <objidl.h>
#include <gdiplus.h>
#include <mmsystem.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "gdiplus.lib")

namespace about_ui {
namespace {

HWND   g_hwnd = nullptr;
HWND   g_owner = nullptr;
Fonts  g_fonts;
int    g_dpi = 96;
double g_s = 1.0;
int    g_W = 620, g_H = 400;

RECT g_okBtn = {};
RECT g_linkBtn[5] = {};
RECT g_repoBtn = {};
RECT g_iconRect = {};
int  g_hover = 0;   // 0=无 1=OK 2..6=链接 7=仓库名 8=软件图标

const wchar_t* kGithub = L"https://github.com/Note-Block/";
const wchar_t* kBilibili = L"https://www.bilibili.com/";
const wchar_t* kEmail = L"mailto:Note_Block@foxmail.com";
const wchar_t* kTelegram = L"https://t.me/The_Note_Block";
const wchar_t* kX = L"https://x.com/The_Note_Block";
const wchar_t* kRepo = L"https://github.com/Note-Block/MouseKeyboard-Stattrack";

struct Link {
    const wchar_t* url;
    int icon;
};
enum { ICON_GITHUB, ICON_BILIBILI, ICON_EMAIL, ICON_TELEGRAM, ICON_X };
const Link kLinks[5] = {
    {kGithub, ICON_GITHUB},
    {kBilibili, ICON_BILIBILI},
    {kEmail, ICON_EMAIL},
    {kTelegram, ICON_TELEGRAM},
    {kX, ICON_X},
};

int S(int v) { return (int)lround(v * g_s); }

enum FxPhase { FX_IDLE = 0, FX_FALL = 1, FX_BREAK = 2, FX_ITEM = 3, FX_DONE = 4 };
struct BreakP {
    float x, y, vx, vy, life;
    COLORREF col;
};
struct FallState {
    float x, y, vy;
};
FallState g_fall = {};
std::vector<BreakP> g_break;
float    g_itemX = 0.0f, g_itemY = 0.0f;
float    g_spin = 0.0f;
int      g_fxPhase = FX_IDLE;
uint64_t g_phaseMs = 0;
uint64_t g_lastTickMs = 0;
uint32_t g_rng = 0x9E3779B9u;
Gdiplus::Bitmap* g_iconBmp = nullptr;

float Rand01() {
    g_rng = g_rng * 1664525u + 1013904223u;
    return ((g_rng >> 8) & 0xFFFFFF) / 16777215.0f;
}

struct Wav {
    WAVEFORMATEX fmt = {};
    std::vector<BYTE> pcm;
};
struct Voice {
    HWAVEOUT hwo = nullptr;
    WAVEHDR hdr = {};
    std::vector<BYTE> pcm;
    bool busy = false;
};
std::map<int, Wav> g_wavCache;
std::vector<Voice*> g_voices;

const Wav* LoadWav(int id) {
    auto it = g_wavCache.find(id);
    if (it != g_wavCache.end()) return &it->second;
    HMODULE mod = GetModuleHandleW(nullptr);
    HRSRC hr = FindResourceW(mod, MAKEINTRESOURCEW(id), L"WAVE");
    if (!hr) return nullptr;
    HGLOBAL hg = LoadResource(mod, hr);
    if (!hg) return nullptr;
    const BYTE* data = (const BYTE*)LockResource(hg);
    DWORD size = SizeofResource(mod, hr);
    if (!data || size < 12) return nullptr;
    Wav w;
    size_t pos = 12;
    bool haveFmt = false, haveData = false;
    while (pos + 8 <= size) {
        const char* tag = (const char*)(data + pos);
        DWORD sz = *(const DWORD*)(data + pos + 4);
        const BYTE* body = data + pos + 8;
        if (sz > size - pos - 8) break;
        if (std::strncmp(tag, "fmt ", 4) == 0 && sz >= 16) {
            std::memcpy(&w.fmt, body, 16);
            w.fmt.cbSize = 0;
            haveFmt = true;
        } else if (std::strncmp(tag, "data", 4) == 0) {
            w.pcm.assign(body, body + sz);
            haveData = true;
        }
        pos += 8 + sz + (sz & 1);
    }
    if (!haveFmt || !haveData || w.pcm.empty()) return nullptr;
    if (g_voices.empty()) {
        for (int i = 0; i < 4; ++i) g_voices.push_back(new Voice());
    }
    auto res = g_wavCache.emplace(id, std::move(w));
    return &res.first->second;
}

void PlayRes(int id) {
    const Wav* w = LoadWav(id);
    if (!w) return;
    Voice* v = nullptr;
    for (auto* p : g_voices) {
        if (!p->busy) { v = p; break; }
        if ((p->hdr.dwFlags & WHDR_DONE) != 0) { p->busy = false; v = p; break; }
    }
    if (!v) return;
    if (v->hwo) {
        waveOutReset(v->hwo);
        if (v->hdr.lpData) waveOutUnprepareHeader(v->hwo, &v->hdr, sizeof(v->hdr));
    } else if (waveOutOpen(&v->hwo, WAVE_MAPPER, &w->fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        v->hwo = nullptr;
        return;
    }
    v->pcm = w->pcm;
    std::memset(&v->hdr, 0, sizeof(v->hdr));
    v->hdr.lpData = (LPSTR)v->pcm.data();
    v->hdr.dwBufferLength = (DWORD)v->pcm.size();
    if (waveOutPrepareHeader(v->hwo, &v->hdr, sizeof(v->hdr)) != MMSYSERR_NOERROR) return;
    if (waveOutWrite(v->hwo, &v->hdr, sizeof(v->hdr)) != MMSYSERR_NOERROR) return;
    v->busy = true;
}

void PlayStone() {
    static const int ids[4] = {IDR_SND_STONE1, IDR_SND_STONE2, IDR_SND_STONE3, IDR_SND_STONE4};
    PlayRes(ids[(int)(Rand01() * 4.0f) & 3]);
}

Gdiplus::Bitmap* IconBmp() {
    if (!g_iconBmp) {
        HICON ico = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP),
                                      IMAGE_ICON, 128, 128, LR_DEFAULTCOLOR);
        if (ico) {
            g_iconBmp = Gdiplus::Bitmap::FromHICON(ico);
            DestroyIcon(ico);
        }
    }
    return g_iconBmp;
}

int FloorY() { return g_H - S(110); }

void StartEgg() {
    g_fxPhase = FX_FALL;
    g_phaseMs = NowMs();
    g_fall.x = (float)(g_iconRect.left + g_iconRect.right) * 0.5f;
    g_fall.y = (float)(g_iconRect.top + g_iconRect.bottom) * 0.5f;
    g_fall.vy = 0.0f;
    g_break.clear();
    g_spin = 0.0f;
    g_lastTickMs = 0;
}

void StepFx() {
    const uint64_t now = NowMs();
    float dt = (g_lastTickMs == 0) ? 0.016f : (float)(now - g_lastTickMs) / 1000.0f;
    g_lastTickMs = now;
    dt = std::clamp(dt, 0.001f, 0.05f);
    if (g_fxPhase == FX_FALL) {
        g_fall.vy += 1600.0f * dt;
        g_fall.y += g_fall.vy * dt;
        if (g_fall.y >= (float)FloorY()) {
            g_fall.y = (float)FloorY();
            g_fxPhase = FX_BREAK;
            g_phaseMs = now;
            PlayStone();
            const float blockSize = (float)S(64);
            Gdiplus::Bitmap* bmp = IconBmp();
            const int bw = bmp ? (int)bmp->GetWidth() : 0;
            const int bh = bmp ? (int)bmp->GetHeight() : 0;
            for (int i = 0; i < 4; ++i) {
                for (int j = 0; j < 4; ++j) {
                    for (int k = 0; k < 4; ++k) {
                        const float ox = (i + 0.5f) / 4.0f - 0.5f;
                        const float oy = (j + 0.5f) / 4.0f - 0.5f;
                        const float oz = (k + 0.5f) / 4.0f - 0.5f;
                        COLORREF col = theme::Text;
                        if (bmp && bw > 0 && bh > 0) {
                            int sx = std::clamp((int)((i + 0.5f) / 4.0f * bw), 0, bw - 1);
                            int sy = std::clamp((int)((j + 0.5f) / 4.0f * bh), 0, bh - 1);
                            Gdiplus::Color c;
                            bmp->GetPixel(sx, sy, &c);
                            if (c.GetA() >= 100)
                                col = RGB(c.GetR(), c.GetG(), c.GetB());
                            else
                                continue;
                        }
                        (void)oz;
                        BreakP p;
                        p.x = g_fall.x + ox * blockSize;
                        p.y = g_fall.y + oy * blockSize;
                        p.vx = ox * 320.0f;
                        p.vy = oy * 320.0f - 40.0f;
                        p.life = 0.55f + Rand01() * 0.45f;
                        p.col = col;
                        g_break.push_back(p);
                    }
                }
            }
        }
    } else if (g_fxPhase == FX_BREAK) {
        for (auto& p : g_break) {
            p.vy += 1300.0f * dt;
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            p.life -= dt;
        }
        g_break.erase(std::remove_if(g_break.begin(), g_break.end(),
                                     [](const BreakP& p) { return p.life <= 0.0f; }),
                      g_break.end());
        if (now - g_phaseMs > 200) {
            g_fxPhase = FX_ITEM;
            g_phaseMs = now;
            g_itemX = g_fall.x;
            g_itemY = (float)FloorY() - S(16);
            g_spin = 0.0f;
        }
    } else if (g_fxPhase == FX_ITEM) {
        POINT mp{};
        bool attracted = false;
        if (GetCursorPos(&mp)) {
            ScreenToClient(g_hwnd, &mp);
            const float dx = (float)mp.x - g_itemX;
            const float dy = (float)mp.y - g_itemY;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d < (float)S(90)) {
                attracted = true;
                g_itemX += dx * 0.20f;
                g_itemY += dy * 0.20f;
                if (d < (float)S(12)) {
                    PlayRes(IDR_SND_POP);
                    g_fxPhase = FX_DONE;
                    g_phaseMs = now;
                }
            }
        }
        if (!attracted) g_spin += dt * 2.0f;
    }
}

void RestoreOwner() {
    if (!g_owner) return;
    EnableWindow(g_owner, TRUE);
    if (IsWindowVisible(g_owner)) SetForegroundWindow(g_owner);
}


bool BuildIconPath(int kind, double left, double top, double w, double h,
                   Gdiplus::GraphicsPath& path) {
    int count = 0;
    const about_icons::Poly* polys = about_icons::Polys(kind, count);
    if (!polys || count <= 0) return false;
    path.SetFillMode(Gdiplus::FillModeAlternate);
    std::vector<Gdiplus::PointF> pts;
    for (int i = 0; i < count; ++i) {
        const float* p = polys[i].pts;
        const int n = polys[i].n;
        if (n < 3) continue;
        pts.resize(n);
        for (int k = 0; k < n; ++k)
            pts[k] = Gdiplus::PointF((Gdiplus::REAL)(left + p[2 * k] * w),
                                     (Gdiplus::REAL)(top + p[2 * k + 1] * h));
        path.AddLines(pts.data(), n);
        path.CloseFigure();
    }
    return path.GetPointCount() > 0;
}


void DrawIcon(HDC dc, int kind, const RECT& r, COLORREF color) {
    RECT b = r;
    InflateRect(&b, -S(7), -S(7));
    const int w = b.right - b.left, h = b.bottom - b.top;
    if (w <= 2 || h <= 2) return;
    Gdiplus::GraphicsPath path;
    if (!BuildIconPath(kind, b.left, b.top, w, h, path)) return;
    Gdiplus::Graphics gfx(dc);
    gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::SolidBrush brush(
        Gdiplus::Color(255, GetRValue(color), GetGValue(color), GetBValue(color)));
    gfx.FillPath(&brush, &path);
}


void DrawCube(HDC dc, float cx, float cy, float side, float spin) {
    Gdiplus::Bitmap* bmp = IconBmp();
    if (!bmp) return;
    const float h = side * 0.5f;
    const float a = spin;
    const float tilt = 0.0f;
    const float ca = std::cos(a), sa = std::sin(a);
    const float ct = std::cos(tilt), st = std::sin(tilt);

    struct V3 { float x, y, z; };
    auto rot = [&](V3 p) -> V3 {
        float x1 = p.x * ca + p.z * sa;
        float z1 = -p.x * sa + p.z * ca;
        float y2 = p.y * ct - z1 * st;
        float z2 = p.y * st + z1 * ct;
        return {x1, y2, z2};
    };
    V3 base[8] = {{-h,-h,-h},{h,-h,-h},{h,h,-h},{-h,h,-h},
                  {-h,-h,h},{h,-h,h},{h,h,h},{-h,h,h}};
    V3 v[8];
    for (int i = 0; i < 8; ++i) v[i] = rot(base[i]);


    struct Face { int c[4]; V3 n; float bright; };
    const Face faces[6] = {
        {{7,6,5,4},{0,0,1},1.00f},    // 前
        {{2,3,0,1},{0,0,-1},0.70f},   // 后
        {{6,2,1,5},{1,0,0},0.84f},    // 右
        {{3,7,4,0},{-1,0,0},0.84f},   // 左
        {{3,2,6,7},{0,1,0},0.94f},    // 上
        {{4,5,1,0},{0,-1,0},0.58f},   // 下
    };
    struct Vis { float depth; int idx; };
    std::vector<Vis> vis;
    for (int f = 0; f < 6; ++f) {
        V3 n = rot(faces[f].n);
        if (n.z <= 0.0f) continue;
        float depth = 0.0f;
        for (int k = 0; k < 4; ++k) depth += v[faces[f].c[k]].z;
        vis.push_back({depth, f});
    }
    std::sort(vis.begin(), vis.end(), [](const Vis& x, const Vis& y) { return x.depth < y.depth; });

    Gdiplus::Graphics gfx(dc);
    gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gfx.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    const Gdiplus::Rect sr(0, 0, (INT)bmp->GetWidth(), (INT)bmp->GetHeight());
    for (const auto& vv : vis) {
        const Face& f = faces[vv.idx];
        Gdiplus::PointF p[3];
        const int idx[3] = {f.c[0], f.c[1], f.c[3]};
        for (int k = 0; k < 3; ++k) {
            const V3& q = v[idx[k]];
            p[k] = Gdiplus::PointF(cx + q.x, cy - q.y);
        }
        Gdiplus::ImageAttributes ia;
        Gdiplus::ColorMatrix cm = {};
        cm.m[0][0] = f.bright; cm.m[1][1] = f.bright; cm.m[2][2] = f.bright;
        cm.m[3][3] = 1.0f; cm.m[4][4] = 1.0f;
        ia.SetColorMatrix(&cm);
        gfx.DrawImage(bmp, p, 3, (Gdiplus::REAL)sr.X, (Gdiplus::REAL)sr.Y,
                      (Gdiplus::REAL)sr.Width, (Gdiplus::REAL)sr.Height, Gdiplus::UnitPixel, &ia);
    }
}

void Layout(HWND hwnd) {
    RECT cr{};
    GetClientRect(hwnd, &cr);
    g_W = cr.right - cr.left;
    g_H = cr.bottom - cr.top;
    const int pad = S(20);
    const int side = S(30), gap = S(10);
    int x = pad;
    for (int i = 0; i < 5; ++i) {
        g_linkBtn[i] = {x, g_H - pad - side, x + side, g_H - pad};
        x += side + gap;
    }
    g_okBtn = {g_W - pad - S(84), g_H - pad - side, g_W - pad, g_H - pad};
    g_repoBtn = {};
}

void OpenLink(const wchar_t* url) {
    ShellExecuteW(nullptr, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
}

int TextW(HDC dc, HFONT font, const wchar_t* s) {
    HGDIOBJ old = SelectObject(dc, font);
    SIZE sz{};
    GetTextExtentPoint32W(dc, s, (int)wcslen(s), &sz);
    SelectObject(dc, old);
    return sz.cx;
}

int HitTest(POINT pt) {
    if (PtInRect(&g_okBtn, pt)) return 1;
    for (int i = 0; i < 5; ++i)
        if (PtInRect(&g_linkBtn[i], pt)) return 2 + i;
    if (g_repoBtn.right > g_repoBtn.left && PtInRect(&g_repoBtn, pt)) return 7;
    if (g_fxPhase == FX_IDLE && PtInRect(&g_iconRect, pt)) return 8;
    return 0;
}

void PaintAll(HDC dc) {
    RECT cr = {0, 0, g_W, g_H};
    FillRectC(dc, cr, theme::Bg);
    const int pad = S(20);
    const int icon = S(64);
    g_iconRect = {pad, pad, pad + icon, pad + icon};

    // 左上角图标 / 彩蛋
    if (g_fxPhase == FX_IDLE) {
        HICON ico = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP),
                                      IMAGE_ICON, icon, icon, LR_DEFAULTCOLOR);
        if (ico) {
            DrawIconEx(dc, pad, pad, ico, icon, icon, 0, nullptr, DI_NORMAL);
            DestroyIcon(ico);
        }
    }

    // 右侧名称与版本
    const int tx = pad + icon + S(16);
    RECT nr = {tx, pad + S(2), g_W - pad, pad + S(34)};
    DrawTextLeft(dc, APP_NAME, nr, g_fonts.title, theme::Text);
    RECT vr = {tx, pad + S(36), g_W - pad, pad + S(60)};
    DrawTextLeft(dc, std::wstring(L"v") + APP_VERSION, vr, g_fonts.label, theme::TextDim);

    // 分隔线
    int divY = pad + icon + S(14);
    HLineC(dc, pad, g_W - pad, divY, theme::Mix(theme::Bg, theme::Border, 0.55));

    // 简介
    int y = divY + S(16);
    RECT l1 = {pad, y, g_W - pad, y + S(24)};
    DrawTextLeft(dc, L"一个 键盘 鼠标 数位板 按键记数与移动统计工具", l1, g_fonts.body, theme::Text);
    y += S(28);

    // 「此项目的 Github 仓库：」+ 可点击仓库名
    const wchar_t* kPrefix = L"此项目的 Github 仓库：";
    const wchar_t* kRepoName = L"MouseKeyboard-Stattrack";
    RECT l2 = {pad, y, g_W - pad, y + S(22)};
    DrawTextLeft(dc, kPrefix, l2, g_fonts.label, theme::TextDim);
    const int bx = pad + TextW(dc, g_fonts.label, kPrefix);
    const int bw = TextW(dc, g_fonts.label, kRepoName);
    g_repoBtn = {bx, y, bx + bw, y + S(22)};
    DrawTextLeft(dc, kRepoName, g_repoBtn, g_fonts.label, (g_hover == 7) ? theme::Hot : theme::Text);
    HLineC(dc, g_repoBtn.left, g_repoBtn.right, g_repoBtn.bottom - S(2),
           (g_hover == 7) ? theme::Hot : theme::TextDim);

    // 作者
    RECT ar = {pad, g_H - pad - S(30) - S(26), g_W - pad, g_H - pad - S(30)};
    DrawTextLeft(dc, L"盒盒Note_Block", ar, g_fonts.label, theme::TextDim);


    for (int i = 0; i < 5; ++i) {
        const RECT& r = g_linkBtn[i];
        bool hov = (g_hover == 2 + i);
        FrameRectC(dc, r, hov ? theme::Text : theme::Mix(theme::Bg, theme::Border, 0.50), 1);
        DrawIcon(dc, kLinks[i].icon, r, hov ? theme::Hot : theme::Text);
    }

    // OK
    {
        const RECT& r = g_okBtn;
        bool hov = (g_hover == 1);
        FillRectC(dc, r, hov ? theme::Mix(theme::Hot, theme::Primary, 0.15) : theme::Hot);
        FrameRectC(dc, r, theme::Hot, 1);
        DrawTextC(dc, L"OK", r, g_fonts.body, theme::Primary,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }


    if (g_fxPhase == FX_FALL) {
        const int side = S(64);
        HICON ico = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP),
                                      IMAGE_ICON, side, side, LR_DEFAULTCOLOR);
        if (ico) {
            DrawIconEx(dc, (int)g_fall.x - side / 2, (int)g_fall.y - side / 2, ico, side, side, 0,
                       nullptr, DI_NORMAL);
            DestroyIcon(ico);
        }
    }

    if (g_fxPhase == FX_BREAK) {
        for (const auto& p : g_break) {
            int half = (int)lround(S(3) * std::clamp(p.life / 0.8f, 0.35f, 1.0f));
            RECT r = {(int)p.x - half, (int)p.y - half, (int)p.x + half, (int)p.y + half};
            FillRectC(dc, r, p.col);
        }
    }


    if (g_fxPhase == FX_ITEM) {
        const float side = (float)S(30);
        const double bob = std::sin((double)g_spin * 2.0) * (double)S(4) + (double)S(4);
        DrawCube(dc, g_itemX, (float)((double)g_itemY - bob), side, g_spin);
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
            COLORREF bcolor = theme::Primary;
            DwmSetWindowAttribute(hwnd, 34, &bcolor, sizeof(bcolor));
            COLORREF capc = theme::Bg;
            DwmSetWindowAttribute(hwnd, 35, &capc, sizeof(capc));
            COLORREF txtc = theme::Text;
            DwmSetWindowAttribute(hwnd, 36, &txtc, sizeof(txtc));
            g_dpi = GetDpiForWindow(hwnd);
            g_s = g_dpi / 96.0;
            Layout(hwnd);
            CreateFonts(g_fonts, g_dpi);
            return 0;
        }
        case WM_SIZE:
            Layout(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_TIMER:
            if (wParam == 1) {
                StepFx();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT cr{};
            GetClientRect(hwnd, &cr);
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, cr.right, cr.bottom);
            HGDIOBJ old = SelectObject(mem, bmp);
            PaintAll(mem);
            BitBlt(dc, 0, 0, cr.right, cr.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            int h = HitTest(pt);
            if (h != g_hover) {
                g_hover = h;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, h ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            int h = HitTest(pt);
            if (h == 1) {
                RestoreOwner();
                DestroyWindow(hwnd);
            } else if (h >= 2 && h <= 6) {
                OpenLink(kLinks[h - 2].url);
            } else if (h == 7) {
                OpenLink(kRepo);
            } else if (h == 8) {
                StartEgg();
                SetTimer(hwnd, 1, 16, nullptr);
                InvalidateRect(hwnd, nullptr, FALSE);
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
            KillTimer(hwnd, 1);
            DestroyFonts(g_fonts);
            if (g_owner) EnableWindow(g_owner, TRUE);
            g_hwnd = nullptr;
            g_fxPhase = FX_IDLE;
            g_break.clear();
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

void RegisterClass(HINSTANCE inst) {
    static ULONG_PTR s_gdiplus = 0;
    if (s_gdiplus == 0) {
        Gdiplus::GdiplusStartupInput in;
        Gdiplus::GdiplusStartup(&s_gdiplus, &in, nullptr);
    }
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = APP_CLASS_ABOUT;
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
    g_fxPhase = FX_IDLE;
    g_break.clear();
    g_hwnd = CreateWindowExW(0, APP_CLASS_ABOUT, L"关于",
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT,
                             S(620), S(400), owner, nullptr, GetModuleHandleW(nullptr), nullptr);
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
    SetWindowPos(g_hwnd, HWND_TOP, x, y, w, h, SWP_NOACTIVATE);
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    EnableWindow(owner, FALSE);
    SetForegroundWindow(g_hwnd);
}

} // namespace about_ui
