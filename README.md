# MouseKeyboard-Stattrack

Windows 键盘 / 鼠标（数位板）使用统计工具。C++ / Win32 原生实现，单文件 exe、无运行时依赖，以管理员权限运行以便在游戏内也能捕获输入。

> 当前为测试版。旧版 AHK 实现（KMCounter）保留在本地 `legacy/` 目录（不入库）。

## 功能

- **键盘**：按扫描码统计每个键的按下次数（主键区 / 小键盘 / 扩展键），104 键标准布局 + `PrtSc` / `ScrLk` / `Pause`，按键下方显示次数，热力图按下次数着色。
- **鼠标 / 数位板（合并统计）**：左键 / 右键 / 中键 / 前进 / 后退 / 滚轮上 / 滚轮下分别计数；移动距离合并为一个数值。
  - 鼠标：`像素 ÷ DPI × 0.0254 = 米`（设置里填 DPI）
  - 数位板：`Δ像素 ÷ 映射区域像素 × 板面毫米 ÷ 1000 = 米`（设置里填板面尺寸并选择映射的显示器）
  - 自动识别：优先使用笔设备的 Raw Input 事件；系统里存在笔设备时，被标记为注入（injected）的鼠标移动也按数位板换算 —— 笔的移动正是以这种形式到达低层钩子的。
  - 笔尖按下等同于鼠标左键（Windows 本身就把笔尖合成成左键）。
- **顶部信息栏**：`键盘敲击` | `鼠标移动` | 两行数值区（左键/右键/中键/[设置][总计]，前进/后退/滚轮上/滚轮下）。
  - 数字不再带「次」，单位 `M` 保留；数字下方另起一行用暗色小字显示自适应单位：次数 ≥ 1 万显示 `x.xxW`，距离 ≥ 1 km 显示 `x.xxKM`。
- **每日视图**：总计、今天、昨天…… 按 ←/↑ 翻上页、→/↓ 翻下页，**到总计页与最早一天会停住**。
- **翻页加速**：
  - 长按方向键：200 ms 后开始连翻，2 秒内由 **1 页/秒** 线性加速到 **20 页/秒**（按时间积分推进，速度连续变化）。
  - 连续点击（间隔 ≤ 180 ms）：1~3 次为 1 页，之后每 5 次升一档 **2 → 5 → 10 → 20 页**；一旦停顿或换方向立刻回到 1 页。
- **日历**：点左上角「总计 / 日期」在按钮下方弹出下拉日历，三种视图窗口尺寸一致：
  - **日历**（日视图，正方形格子，7×6）
  - **月历**（12 个月，正方形格子）
  - **年历**（年份长条列表，上下翻页）
  - 每个视图右上角都有「总计」按钮，可一键回到总计页。
  - **今天**用亮色粗框标出；**当前主界面正在预览的日期**用四角框标出。
  - 热力图权重：键盘 60% + 移动距离 20% + 鼠标按键 20%；格子里写「键盘:xxxx」「鼠标:xxxxM,xxxx」。
- **每天 5:00 换日**（可配置），跨夜自动切换并保存。
- **开机启动**：首次运行（管理员）全自动写入任务计划「MouseKeyboard-Stattrack」，登录时以最高权限启动（不弹 UAC），进程再提升为 HIGH 优先级，无需任何点击。
- **托盘常驻**：单击切换显示/隐藏，**双击直接打开统计窗口**；右键菜单含回到总计页、设置、暂停记录、开机启动、退出。

## 截图

| 主界面（总计 / 当天） | 日历（日视图） |
| --- | --- |
| ![主界面](docs/screens/main.png) | ![日历](docs/screens/calendar-day.png) |

| 月历 | 年历 | 设置 |
| --- | --- | --- |
| ![月历](docs/screens/calendar-month.png) | ![年历](docs/screens/calendar-yearlist.png) | ![设置](docs/screens/settings.png) |

> 截图使用 `tools/seed_data.py` 生成的演示数据（正式数据已按要求清空）。

## 自定义标题（作者标注）

窗口标题（任务栏按钮、Alt+Tab 同步）是写死的，在 [src/common.h](src/common.h)：

```cpp
// 原名：MouseKeyboard-Stattrack v1.0.0
#define APP_TITLE       APP_NAME L" v" APP_VERSION

// 想加作者标注就改成（示例）：
#define APP_TITLE       APP_NAME L" v" APP_VERSION L": 想说的话"
```

改完重新编译（VS 里 `Ctrl+Shift+B` 或 `.\build.ps1`）即可，不需要改别的地方。

## 使用

1. 双击 `MouseKeyboard-Stattrack.exe`（会请求管理员权限，必须同意，否则无法捕获游戏内的键鼠）。
2. 数据保存在 **exe 同目录的 `data\`**，设置在同目录 `settings.ini`。
3. 托盘图标右键可打开设置、暂停记录、关闭开机启动。

默认参数：DPI = 800、数位板 = 250 × 150 mm、每天 5:00 换日、历史永久保留。
**请先在设置里改成你自己鼠标的真实 DPI 与数位板有效尺寸**，否则移动距离不准确。

## 从源码构建

需要 Visual Studio 2022（含“使用 C++ 的桌面开发”工作负载）。

### 方式一：Visual Studio（推荐）

1. 双击 `MouseKeyboard-Stattrack.sln` 用 VS 打开；
2. 工具栏把配置切到 **Release**、平台 **x64**（想调试就选 **Debug**）；
3. `Ctrl+Shift+B`（或菜单「生成 → 生成解决方案」）；
4. 产物：
   - Release → `dist\MouseKeyboard-Stattrack.exe`（**requireAdministrator**，正式使用）
   - Debug → `dist\MouseKeyboard-Stattrack-dev.exe`（**asInvoker**，不需要 UAC，方便调试）
5. 调试时在「项目属性 → 调试 → 命令」里指向上面的 exe 即可（已在 `OutDir` 里生成）。

清单由 `res\app.rc` 按配置内嵌：Debug 定义 `DEVBUILD` → `app_dev.manifest`（asInvoker），Release → `app.manifest`（requireAdministrator）。项目里已加 `/MANIFEST:NO` 关闭链接器自带的清单，避免资源重复。

### 方式二：命令行脚本

```powershell
.\build.ps1          # 发布版：requireAdministrator 清单，输出 dist\MouseKeyboard-Stattrack.exe
.\build.ps1 -Dev     # 调试版：asInvoker 清单（不需要管理员即可运行），输出 dist\...-dev.exe
.\build.ps1 -Clean   # 清理后重建
```

也可以直接用 MSBuild：

```powershell
& "C:\Program Files\Microsoft Visual Studio\2022\*\MSBuild\Current\Bin\MSBuild.exe" `
    MouseKeyboard-Stattrack.sln /p:Configuration=Release /p:Platform=x64 /m
```

图标由 `res/icon.png` 生成：`python tools\make_icon.py` → `res/app.ico`（自动生成 16~256 多尺寸）。

## 目录结构

```
src/             C++ 源码
  main.cpp       进程入口、托盘、定时器、任务计划
  ui.cpp         主窗口：顶部信息栏 + 键盘热力图 + 翻页加速
  calendar.cpp   下拉日历：日历 / 月历 / 年历
  settings.cpp   设置窗口
  input.cpp      低层键盘/鼠标钩子 + Raw Input 设备识别
  store.cpp      按天二进制存储、总计、日索引
  layout.cpp     104+3 键布局（单位坐标 + 扫描码）
  theme.cpp/h    配色、热力渐变、自适应文字色、GDI 绘制
  autostart.cpp  任务计划注册（COM API）
res/             图标源（icon.png → app.ico）、清单、资源脚本
tools/           图标生成、旧数据导入、演示数据、截图/自测脚本
docs/screens/    README 用截图
legacy/          旧版 AHK 实现（本地保留，未入库）
```

## 数据格式

`data\YYYYMMDD.dat`（每日）与 `data\total.dat`（总计），固定 4192 字节：

```
0   char[4]  "MKST"
4   uint32   版本(2)
8   uint32   日期(YYYYMMDD，total 为 0)
16  uint64   keys, lb, rb, mb, back, forward, wheelUp, wheelDown
80  double   moveMeters
88  double   保留
96  uint64   kc[512]   // 扫描码 | (扩展位<<8)
```

写入采用「临时文件 + 原子替换」，每 15 秒落盘一次，退出时再保存一次。版本 1 的文件仍可读取（双距离字段自动相加）。

## 旧数据迁移（可选）

```powershell
python tools\import_legacy.py legacy\KMCounter.ini dist\data 400 2560
```

- 旧版没有区分前进/后退（`xbcount` 合并）→ 全部计入「后退」；滚轮上下合并 → 一半计入上、一半计入下。
- 旧版距离按「屏幕物理宽度/像素」计算，工具按 `scale = 屏幕宽 × 25.4 ÷ (旧屏幕毫米宽 × 新 DPI)` 折算。
- 旧数据里单日约 48 万米的 5 天异常值会自动用正常日中位数替换并打印出来。
- 总计按导入后的日文件重新求和（与日历口径一致）。

## 已知限制

- 部分带反作弊 / 独占全屏 Raw Input 的游戏可能屏蔽低层钩子，此时无法记录（Windows 层面限制，与权限无关）。
- 数位板识别依赖 HID Digitizer 设备上报与系统合成的鼠标事件；若驱动只走 WinTab（不移动光标），则无法统计笔的移动（设置里可试「全部按数位板尺寸」）。
- 自动模式下，纯软件注入的鼠标移动（宏、远程桌面等）在检测到笔设备时会被归入数位板换算（两者已合并，只影响距离系数）。
- 键盘会过滤 `LLKHF_INJECTED`（软件模拟 / 宏不计数）；鼠标与笔不做过滤。
- `Pause` 与 `NumLock` 的扫描码在低层钩子里存在歧义，代码按虚拟键纠正。

## 许可

个人项目，未指定开源协议。
