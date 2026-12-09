#pragma once
#include "common.h"

// ---------------------------------------------------------------------------
//  主题色（全部集中在这里，方便一次性调色）
// ---------------------------------------------------------------------------
namespace theme {

// 基础色（按需求给定）
inline constexpr COLORREF Bg        = RGB(0x1a, 0x1b, 0x26); // 暗色背景
inline constexpr COLORREF Primary   = RGB(0x29, 0x35, 0x5a); // 主色（UI 强调）
inline constexpr COLORREF Border    = RGB(0xa9, 0xaf, 0xcd); // 灰色边线

// 派生色
inline constexpr COLORREF PanelBg   = RGB(0x15, 0x16, 0x1e);
inline constexpr COLORREF Text      = RGB(0xcd, 0xd2, 0xe6);
inline constexpr COLORREF TextDim   = RGB(0x7c, 0x84, 0xa8);
inline constexpr COLORREF TextFaint = RGB(0x45, 0x4b, 0x68);
inline constexpr COLORREF KeyBorder = RGB(0x6c, 0x74, 0x96); // 键位边线（同系灰，暗一档）
inline constexpr COLORREF Hover     = RGB(0x33, 0x3a, 0x55);
inline constexpr COLORREF Hot       = RGB(0x6d, 0x8f, 0xf2); // 热力图最亮（浅蓝）

COLORREF Mix(COLORREF a, COLORREF b, double t);                     // t=0→a, 1→b
COLORREF Heat(double t, COLORREF cold = Bg, COLORREF hot = Hot); // 热力色（三段渐变）
int      Luma(COLORREF c);              // 亮度 0..255
COLORREF OnFill(COLORREF fill);         // 填充色上的主文字色
COLORREF OnFillDim(COLORREF fill);      // 填充色上的次要文字色

} // namespace theme

// ---------------------------------------------------------------------------
//  字体
// ---------------------------------------------------------------------------
struct Fonts {
    HFONT title = nullptr;   // 左上角“总计/日期”
    HFONT big = nullptr;     // 大号数字
    HFONT stat = nullptr;    // 面板数值
    HFONT label = nullptr;   // 面板标签
    HFONT body = nullptr;    // 正文（设置窗口）
    HFONT key = nullptr;     // 键帽文字
    HFONT keySm = nullptr;   // 键帽长文字
    HFONT keyCount = nullptr;// 键帽下方次数
    HFONT cell = nullptr;    // 日历单元格数字（年列表）
    HFONT cellBig = nullptr; // 日历正方形格子的大数字
    HFONT cellSm = nullptr;  // 日历单元格统计
    HFONT cellXs = nullptr;  // 日视图小格的统计
    HFONT tiny = nullptr;    // 其它小字
};

void CreateFonts(Fonts& f, int dpi);
void DestroyFonts(Fonts& f);

// ---------------------------------------------------------------------------
//  GDI 小工具
// ---------------------------------------------------------------------------
void FillRectC(HDC dc, const RECT& r, COLORREF c);
void FrameRectC(HDC dc, const RECT& r, COLORREF c, int w = 1);
void HLineC(HDC dc, int x1, int x2, int y, COLORREF c);
void VLineC(HDC dc, int y1, int y2, int x, COLORREF c);
void DrawTextC(HDC dc, const std::wstring& s, const RECT& r, HFONT font, COLORREF c,
               UINT flags = DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
void DrawTextRight(HDC dc, const std::wstring& s, const RECT& r, HFONT font, COLORREF c,
                   UINT extra = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
void DrawTextLeft(HDC dc, const std::wstring& s, const RECT& r, HFONT font, COLORREF c,
                  UINT extra = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

// 双缓冲：BeginPaint 时创建、EndPaint 时释放
struct BackBuffer {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HBITMAP old = nullptr;
    HDC screen = nullptr;
    HWND hwnd = nullptr;
    int w = 0, h = 0;
    bool Begin(HWND hwnd);
    void End();
};
