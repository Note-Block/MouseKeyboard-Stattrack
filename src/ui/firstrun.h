#pragma once
#include "core/common.h"

namespace firstrun {
void RegisterClass(HINSTANCE inst);
void Show(HWND owner);
void SetOnClosed(void (*cb)());   // 首次运行窗口关闭后回调
bool IsOpen();
} // namespace firstrun
