#pragma once
#include "core/common.h"

namespace appearance {
void RegisterClass(HINSTANCE inst);
void Open(HWND owner);
void Close();
bool IsOpen();
} // namespace appearance
