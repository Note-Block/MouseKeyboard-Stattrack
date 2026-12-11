#pragma once
#include "core/common.h"

namespace input {

struct DeviceStatus {
    int  configuredMode = 0; // 0 自动 1 全部按鼠标 2 全部按数位板
    bool hooksOK = false;
    bool rawActive = false;  // Raw Input 最近是否收到移动事件
};

void Configure();   // 读取 g_cfg：DPI、板面尺寸、模式、映射矩形
bool Install();
void Uninstall();
void SetPaused(bool paused);
bool Paused();
DeviceStatus Status();

} // namespace input
