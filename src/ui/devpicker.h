#pragma once
#include "core/common.h"

namespace devpicker {

enum class Mode { Mouse, Tablet, All };

void RegisterClass(HINSTANCE inst);
void Open(HWND owner, Mode mode);
void Close();
bool IsOpen();

} // namespace devpicker
