#pragma once
#include "core/common.h"

namespace heatgrad {
void RegisterClass(HINSTANCE inst);
void Open(HWND owner);
void Close();
bool IsOpen();
} // namespace heatgrad
