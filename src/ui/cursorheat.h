#pragma once
#include "core/common.h"

// 光标热力图渲染：多显示器布局 + 热力着色 + 平移缩放
namespace cursorheat {

struct Params {
    uint32_t dayKey = 0;   // 0 = 总计
    bool     move = false; // false=点击 true=移动
    int      range = 16;   // 影响范围（px）
    int      hardness = 0; // 影响硬度 0-100
    int      mode = 2;     // 色阶 0 线性 1 平方根 2 幂律 3 对数
};

// 把热力图（显示器虚线框 + 热力）画进 dst 的 rc 区域
//   zoom   : 1.0 = 恰好容纳世界范围；>1 放大
//   offset : 面板内的平移（物理像素）
void Paint(HDC dst, const RECT& rc, const Params& p, double zoom, POINT offset);

// 冻结缓存：布局管理器预览时忽略数据版本变化，避免反复重渲染
void SetFrozen(bool frozen);

// 清空所有热力缓存（切换主题/数据时）
void ClearCaches();

// 世界范围（虚拟桌面物理像素，含显示器与记录网格的外接矩形）
RECT WorldRect(const Params& p);


} // namespace cursorheat
