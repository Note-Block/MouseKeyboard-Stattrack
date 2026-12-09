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
void   ShowWindow_(bool show);
HWND   Window();
} // namespace ui
