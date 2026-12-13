#pragma once
#include "core/common.h"

namespace calendar {
void RegisterClass(HINSTANCE inst);
void Open(HWND owner, uint32_t dayKey);
void Close();
bool IsOpen();
} // namespace calendar
