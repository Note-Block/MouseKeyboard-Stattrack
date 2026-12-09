# MouseKeyboard-Stattrack

Windows 键盘 / 鼠标（数位板）使用统计工具。C++ / Win32 原生实现，单文件 exe、无运行时依赖，以管理员权限运行以便在游戏内也能捕获输入。

> 本仓库为第一版（测试版）。旧版 AHK 实现（KMCounter）保留在本地 `legacy/` 目录作参考，未纳入版本库。

## 功能

- **键盘**：记录每个键（按扫描码区分主键区 / 小键盘 / 扩展键）的按下次数，104 键标准布局热力图，每个键下方显示次数。
- **鼠标**：左键 / 右键 / 中键 / 前进 / 后退 / 滚轮上 / 滚轮下 分别计数；**移动距离**按 `像素 ÷ DPI × 0.0254 = 米` 换算。
- **数位板 / 触控笔**：自动识别笔设备（Raw Input），笔在板面上的移动按 **板面尺寸** 换算成米（`Δ像素 ÷ 映射区域像素 × 板面毫米`），笔尖按下等同于鼠标左键。
  - 自动识别规则：优先使用笔设备的 Raw Input 事件；若系统里存在笔设备，则「被标记为注入（injected）的鼠标移动」也按数位板换算 —— 笔的移动正是以这种形式到达低层钩子的（旧版 AHK 正是因为过滤了注入事件才完全记录不到数位板）。
  - 设置里可切换「自动识别 / 强制鼠标 / 强制数位板」。
- **每日视图**：总计、今天、昨天…… 按 ←/↑ 翻上页、→/↓ 翻下页（首尾循环），滚轮也可翻页。
- **日历**：点左上角「总计 / 日期」弹出日历，日 → 年 → 年列表 三级视图，全部为热力图（键盘 60% + 鼠标移动 20% + 鼠标按键 20%）。
- **每天 5:00 换日**（可配置），跨夜自动切换并保存。
- **开机启动**：写入任务计划「MouseKeyboard-Stattrack」，登录时以**最高权限**启动（不弹 UAC），进程再提升为 **HIGH 优先级**。
- **托盘常驻**：显示/隐藏、回到总计页、设置、暂停记录、开机启动、退出。

## 截图

| 主界面（总计 / 当天） | 日历（日视图热力图） |
| --- | --- |
| ![主界面](docs/screens/main.png) | ![日历](docs/screens/calendar-day.png) |

| 年视图 | 年列表 | 设置 |
| --- | --- | --- |
| ![年视图](docs/screens/calendar-year.png) | ![年列表](docs/screens/calendar-yearlist.png) | ![设置](docs/screens/settings.png) |

> 截图中的数字来自 `tools/seed_data.py` 生成的演示数据。

## 使用

1. 双击 `MouseKeyboard-Stattrack.exe`（会请求管理员权限，必须同意，否则无法捕获游戏内的键鼠）。
2. 首次运行会在同目录生成 `settings.ini` 与 `data\`，并自动注册开机启动任务。
3. 托盘图标右键可打开设置、暂停记录、关闭开机启动。

默认参数：DPI = 800、数位板 = 250 × 150 mm、每天 5:00 换日、历史永久保留。
**请先在设置里改成你自己鼠标的真实 DPI 与数位板有效尺寸**，否则移动距离不准确。

## 从源码构建

需要 Visual Studio 2022（含“使用 C++ 的桌面开发”工作负载）。

```powershell
.\build.ps1          # 发布版：requireAdministrator 清单，输出 dist\MouseKeyboard-Stattrack.exe
.\build.ps1 -Dev     # 调试版：asInvoker 清单（不需要管理员即可运行），输出 dist\...-dev.exe
.\build.ps1 -Clean   # 清理后重建
```

## 目录结构

```
src/             C++ 源码
  main.cpp       进程入口、托盘、定时器、任务计划
  ui.cpp         主窗口：键盘热力图 + 顶部统计栏 + 翻页
  calendar.cpp   日历弹窗：日 / 年 / 年列表
  settings.cpp   设置窗口
  input.cpp      低层键盘/鼠标钩子 + Raw Input 设备识别
  store.cpp      按天二进制存储、总计、日索引
  layout.cpp     104 键布局（单位坐标 + 扫描码）
  theme.cpp/h    配色与 GDI 绘制
  autostart.cpp  任务计划注册（COM API）
res/             图标、清单、资源脚本
tools/           图标生成、测试数据生成、截图/自测脚本
docs/screens/    README 用截图
legacy/          旧版 AHK 实现（本地保留，未入库）
```

## 数据格式

`data\YYYYMMDD.dat`（每日）与 `data\total.dat`（总计），固定 4192 字节：

```
0   char[4]  "MKST"
4   uint32   版本(1)
8   uint32   日期(YYYYMMDD，total 为 0)
16  uint64   keys, lb, rb, mb, back, forward, wheelUp, wheelDown
80  double   mouseMeters, penMeters
96  uint64   kc[512]   // 扫描码 | (扩展位<<8)
```

写入采用「临时文件 + 原子替换」，每 15 秒落盘一次，退出时再保存一次。

## 已知限制

- 部分带反作弊 / 独占全屏 Raw Input 的游戏可能屏蔽低层钩子，此时无法记录（这是 Windows 层面的限制，与权限无关）。
- 数位板识别依赖 HID Digitizer 设备上报与系统合成的鼠标事件；若你的驱动只走 WinTab（不移动光标），则无法统计笔的移动（设置里可试「强制数位板」）。
- 自动模式下，纯软件注入的鼠标移动（宏、远程桌面等）在检测到笔设备时会被归入「数位板移动」。
- 只统计物理输入：键盘会过滤 `LLKHF_INJECTED`（软件模拟 / 宏不计数）；鼠标与笔不做过滤（笔的输入会被系统标记为注入事件）。

## 许可

个人项目，未指定开源协议。
