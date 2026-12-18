#pragma once
#include "core/common.h"

namespace ui {
void   RegisterClass(HINSTANCE inst);
HWND   Create(HINSTANCE inst);
void   Navigate(int delta);
void   GoToDay(uint32_t dayKey);
void   ResetFirstPage();
void   Repaint();
void   Relayout();
void   SetUserScale(double s);  // 0.5~2.0，同时写回 g_cfg.winScale
double UserScale();
void   OnDayRollover();
uint32_t CurrentDayKey();
int    CurrentPage();
HWND   Window();
RECT   DateButtonScreenRect(); // 左上角日期按钮下沿的屏幕坐标
// 供布局管理器绘制元素预览（真实数据）
void   PaintModulePreview(HDC dc, int type, int variant, const RECT& rect, uint32_t dayKey);
RECT   PanelScreenRect();      // 顶部详细信息面板的屏幕矩形
void   ShowWindow_(bool show);
void   CenterOnScreen();
void   RefreshFrameTheme();    // 配色变化后立刻刷新标题栏/边框颜色        // 把主窗口居中到鼠标所在显示器（自救用）
} // namespace ui
