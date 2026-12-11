#pragma once
#include "core/common.h"

namespace theme {

// 5 个可配置颜色，全部由用户控制，没有任何自动派生：
//   primary 主题色 = 窗口背景
//   bg      低光色 = 面板等深色背景
//   hot     高光色 = 重要按钮 / 键帽计数 / 面板单位小字
//   border  边框色 = 所有线框 / 面板标签小字
//   text    字体色 = 其余文字
struct Palette {
    COLORREF primary = RGB(0x1a, 0x1b, 0x26); // 主题色（背景）
    COLORREF hot     = RGB(0x6d, 0x8f, 0xf2); // 高光色
    COLORREF bg      = RGB(0x13, 0x14, 0x1c); // 低光色（面板背景）
    COLORREF border  = RGB(0x6f, 0x78, 0x99); // 边框色
    COLORREF text    = RGB(0xcd, 0xd2, 0xe6); // 字体色
};

Palette DefaultPalette();
void    SetPalette(const Palette& p);  // 重算所有派生色
const Palette& CurrentPalette();

// 基础色
extern COLORREF Bg;
extern COLORREF Primary;
extern COLORREF Border;
extern COLORREF Hot;

// 派生色
extern COLORREF PanelBg;
extern COLORREF Text;
extern COLORREF TextDim;
extern COLORREF TextFaint;
extern COLORREF KeyBorder;
extern COLORREF Hover;

// ---- 热力图渐变 ----
// mid：该色标与下一个色标之间的"过渡中点"
struct HeatStop {
    double   pos = 0.0;   // 0..1
    COLORREF color = 0;
    double   mid = 0.5;
};
struct HeatGradient {
    std::vector<HeatStop> colors;
};

HeatGradient DefaultHeatGradient();      // 高光色(热) → 低光色(冷)，不透明度 100%
void         SetHeatGradient(const HeatGradient& g);
HeatGradient CurrentHeatGradient();      // 排序过的拷贝
void         LoadHeatGradient();         // 从 settings.ini 的 [heat] 读取
void         SaveHeatGradient();

COLORREF Mix(COLORREF a, COLORREF b, double t);   // t=0→a, 1→b
COLORREF Heat(double t);                          // 0=最冷 1=最热，按渐变取样
COLORREF HeatAt(double pos);                      // pos 0=最热 1=最冷（编辑器用）
int      Luma(COLORREF c);              // 亮度 0..255
COLORREF OnFill(COLORREF fill);         // 填充色上的主文字色
COLORREF OnFillDim(COLORREF fill);      // 填充色上的次要文字色
COLORREF OnKeycap(COLORREF fill);      // 键帽文字：字体色；与键帽太接近时翻转亮度

} // namespace theme

// ---------------------------------------------------------------------------
//  字体
// ---------------------------------------------------------------------------
struct Fonts {
    HFONT title = nullptr;   // 左上角“总计/日期”
    HFONT big = nullptr;     // 大号数字
    HFONT stat = nullptr;    // 面板数值
    HFONT label = nullptr;   // 面板标签
    HFONT body = nullptr;    // 正文
    HFONT key = nullptr;     // 键帽文字
    HFONT keySm = nullptr;   // 键帽长文字
    HFONT keyCount = nullptr;// 键帽下方次数
    HFONT cell = nullptr;    // 日历单元格数字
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
