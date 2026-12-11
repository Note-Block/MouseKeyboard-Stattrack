#pragma once
#include "core/common.h"

namespace firstrun {
void RegisterClass(HINSTANCE inst);
void Show(HWND owner);
bool IsOpen();
} // namespace firstrun
