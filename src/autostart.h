#pragma once
#include "common.h"

namespace autostart {
bool Query();    // 任务是否存在
bool Enable();   // 创建/更新（需要管理员）
bool Disable();  // 删除（需要管理员）
} // namespace autostart
