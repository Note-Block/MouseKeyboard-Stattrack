#pragma once
#include "core/common.h"

// 光标热力图数据层
//   - 点击 / 移动 两套网格，格子 = 4 物理像素
//   - 记录空间原点 = 主显示器左上角（首次确定后持久化），布局变化只扩不改
//   - 文件：data\光标\YYYY\MM\YYYYMMDD.dat，总计 data\光标\total.dat
namespace cursorstore {

struct GridView {
    const uint32_t* click = nullptr;
    const uint32_t* move = nullptr;
    int   w = 0, h = 0;             // 网格宽高（格）
    int   cellPx = 4;
    int   originX = 0, originY = 0; // 记录空间原点（主显示器左上角，物理像素）
    bool  valid = false;
};

bool Init();      // 建目录、加载今日与总计、按当前显示器布局扩展
void Shutdown();  // 保存并释放
void SaveAll();   // 立即落盘
void OnTimer();   // 换日检测 + 每 15 秒落盘（由主定时器调用）

// 记录一个点（屏幕物理坐标）；超出记录空间会自动扩展
void AddClick(int screenX, int screenY);
void AddMove(int screenX, int screenY);

// 渲染取数：dayKey = 0 表示总计；返回 false 表示没有数据
bool GetView(uint32_t dayKey, GridView& out);

// 统计某视图的最大计数（归一化用；0 表示无数据）
void MaxOf(const GridView& v, uint32_t& maxClick, uint32_t& maxMove);

// 当前逻辑日（与键盘统计一致）
uint32_t TodayKey();

// 数据版本号：每次落点/换日 +1，渲染用它做缓存失效
uint64_t DataStamp();

// 历史日后台加载完成后通知的窗口（界面收到信号后重绘）
void SetNotifyWindow(HWND hwnd);

} // namespace cursorstore
