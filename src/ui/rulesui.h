#pragma once
#include "core/common.h"

namespace rulesui {
void RegisterClass(HINSTANCE inst);
void Open(HWND owner);   // 打不开时返回已有的窗口
} // namespace rulesui
