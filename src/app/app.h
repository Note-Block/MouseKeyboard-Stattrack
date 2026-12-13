#pragma once
#include "core/common.h"

namespace app {
HWND MainWindow();
void ShowMainWindow();
void HideMainWindow();
void ToggleMainWindow();
void RequestQuit();
void OpenSettings();
void ShowFirstRun();
void RefreshIcons();
void ToggleAutostart();
bool AutostartEnabled();
void RefreshTray();
void ApplySettings();
void OnInputHooksLost();
} // namespace app
