#pragma once
#include "core/common.h"

namespace autostart {
bool Query();    // 任务是否存在
bool Enable();   // 创建/更新
bool Disable();  // 删除
} // namespace autostart
