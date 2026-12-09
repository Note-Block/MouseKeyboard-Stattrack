// MouseKeyboard-Stattrack - 通用头文件
#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <commctrl.h>

#include "resource.h"   // 资源 ID（编译时 /I res）

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// 应用标识
#define APP_NAME        L"MouseKeyboard-Stattrack"
#define APP_NAME_SHORT  L"MKStattrack"
#define APP_VERSION     L"1.0.0"

// ┌──────────────────────────────────────────────────────────────────────┐
// │ 标题栏文字就写死在这里（任务栏、Alt+Tab 也用它）                        │
// │ 想在名字后面加作者标注，把下面这行改成（示例）：                        │
// │   #define APP_TITLE  APP_NAME L" v" APP_VERSION L": 想说的话"          │
// └──────────────────────────────────────────────────────────────────────┘
#define APP_TITLE       APP_NAME L" v" APP_VERSION
#define APP_CLASS_MAIN  L"MKStat_MainWnd"
#define APP_CLASS_CAL    L"MKStat_Calendar"
#define APP_CLASS_SET    L"MKStat_Settings"
#define APP_MUTEX       L"Local\\MouseKeyboard-Stattrack_Mutex"
#define APP_TASK_NAME   L"MouseKeyboard-Stattrack"

// 自定义消息
#define WM_APP_TRAY         (WM_APP + 1)
#define WM_APP_SHOW         (WM_APP + 2)
#define WM_APP_ROLLOVER     (WM_APP + 3)
#define WM_APP_INPUT_STATE  (WM_APP + 4)

// 键盘扫描码槽位数：scancode(0x00-0xFF) | extended(0x100)
static constexpr int KEY_SLOTS = 512;

// 日志（data/log.txt）
void LogLine(const wchar_t* fmt, ...);
