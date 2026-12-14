#pragma once
#include "core/common.h"

// 名单：按「当前前台程序」决定是否记录光标移动、光标点击、按键，
// 以及把哪些按键当作光标点击（例如 osu! 的 Z/X/C）。
namespace rules {

struct Rule {
    std::wstring note;                     // 备注
    std::wstring path;                     // 程序完整路径，可含 %UserName% 等环境变量
    bool move = true;                      // 记录光标移动
    bool click = true;                     // 记录光标点击
    bool keys = true;                      // 记录按键
    std::vector<std::wstring> clickKeys;   // 当作光标点击的按键名（Z / X / C / F1 ...）
};

void Load();                 // 读取 rules.ini；文件不存在时写入默认规则
void Save();
std::vector<Rule>& List();
const Rule* Active();        // 当前前台进程命中的规则；没有则 nullptr

bool RecordMove();
bool RecordClick();
bool RecordKey();
bool KeyIsClick(unsigned vk);        // 当前规则下该虚拟键是否映射为点击
std::wstring KeyName(unsigned vk);   // 虚拟键 -> 名字（Z / 1 / F1 / SPACE ...）

} // namespace rules
