#pragma once
#include "common.h"

namespace ui {
void   RegisterClass(HINSTANCE inst);
HWND   Create(HINSTANCE inst);
void   Navigate(int delta);
void   GoToDay(uint32_t dayKey);
void   ResetFirstPage();
void   Repaint();
void   Relayout();
void   OnDayRollover();
uint32_t CurrentDayKey();
int    CurrentPage();
HWND   Window();
RECT   DateButtonScreenRect(); // 左上角日期按钮下沿的屏幕坐标（用于日历下拉定位）
void   ShowWindow_(bool show);
} // namespace ui
