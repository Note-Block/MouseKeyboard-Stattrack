#pragma once
#include "core/common.h"
#include "ui/theme.h"

struct Settings {
    int    dpi = 800;          // 鼠标 DPI（像素→米）
    double tabletWmm = 250.0;  // 数位板有效宽度 mm
    double tabletHmm = 150.0;  // 数位板有效高度 mm
    int    deviceMode = 0;     // 0=自动识别 1=强制鼠标 2=强制数位板
    int    tabletMap = 0;      // 0=主显示器 1..N=第N个显示器 -1=全部显示器
    int    dayStartHour = 5;   // 每天几点换日
    int    retentionDays = 0;  // 历史保留天数，0=永久
    int    paused = 0;         // 暂停记录
    int    firstRunDone = 0;   // 首次运行提示是否已看过
    int    winX = INT_MIN, winY = INT_MIN; // 主窗口位置
    int    winScale = 80;                  // 主窗口缩放百分比（50~200），默认 80% 给右侧面板留空间
    int    autoInstallTask = 1;            // 启动时自动注册开机启动任务（仅当任务不存在）
    // 外观配色（0xRRGGBB 形式存盘，见 theme::Palette）
    int    themePrimary = 0x1a1b26;   // 主题色（窗口背景）
    int    themeHot     = 0x6d8ff2;   // 高光色
    int    themeBg      = 0x13141c;   // 低光色（面板背景）
    int    themeBorder  = 0x6f7899;   // 边框色
int    themeText    = 0xcdd2e6;   // 字体色
    // 光标热力图
    int    cursorRange = 10;      // 影响范围（px），1~256
    int    cursorHardness = 0;    // 影响硬度 0~100（%）
    int    cursorSpeed = 50;      // 移动速度阈值（cm/s ×100），默认 0.5 cm/s
    int    cursorColorMode = 4;   // 色阶 0 线性 1 平方根 2 幂律 3 对数 4 自动 5 双对数
};

extern Settings g_cfg;

void LoadSettings();
void SaveSettings();
void SaveWindowPos(HWND hwnd);

// 显示器信息（设置界面用）
struct MonitorInfo {
    int  index;        // 1 起
    RECT rc;           // 桌面坐标
    bool primary;
    std::wstring name;
    std::wstring label; // 例如 “显示器 1 (2560×1440) 主屏”
};
std::vector<MonitorInfo> EnumMonitorList();
RECT MapRectForTablet(int tabletMap); // 数位板映射到的显示区域（桌面坐标）
theme::Palette PaletteFromSettings(); // 把 g_cfg 里的配色取出来
