#pragma once
#include "core/common.h"

namespace appicon {

void  Build();            // 按当前主题重建全部尺寸的图标（会销毁旧图标）
void  Destroy();          // 退出时释放
HICON ForSize(int px);      // 取最接近指定像素尺寸的图标
HICON Big();              // 任务栏 / 窗口大图标
HICON Small();            // 托盘小图标
void  ApplyToWindow(HWND hwnd);   // 给窗口标题栏设置大/小图标

} // namespace appicon
