#pragma once
#include "core/common.h"

// 一个键位：坐标以“键宽”为单位，y 以“键高”为单位
struct KeyDef {
    const wchar_t* label;
    int id;   // scancode | (extended << 8)
    float x, y, w, h;
};

namespace kbl {

inline constexpr int   Cols = 23; // 主区15 + 间隔0.5 + 导航区3 + 间隔0.5 + 小键盘4
inline constexpr int   Rows = 6;
inline constexpr float MainWidth = 15.0f;
inline constexpr float NavX = 15.5f;
inline constexpr float NumX = 19.0f;

const std::vector<KeyDef>& Keys();

// 把 id 转成可读名称（用于设置界面/调试）
std::wstring KeyName(int id);

} // namespace kbl
