#pragma once
#include "core/common.h"

namespace settings_ui {
void RegisterClass(HINSTANCE inst);
void Open(HWND owner);
void Close();
bool IsOpen();
} // namespace settings_ui
