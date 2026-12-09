#pragma once
#include "common.h"

namespace input {

struct DeviceStatus {
    int          configuredMode = 0; // 0 自动 1 强制鼠标 2 强制数位板
    int          activeMode = 0;     // 0 鼠标 1 数位板（当前判定）
    bool         hooksOK = false;
    std::wstring tabletName;         // 检测到的笔设备名，未检测到为空
};

void Configure();   // 读取 g_cfg：DPI、板面尺寸、模式、映射矩形
bool Install();
void Uninstall();
void SetPaused(bool paused);
bool Paused();
DeviceStatus Status();

} // namespace input
