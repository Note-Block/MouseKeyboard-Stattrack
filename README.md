# MouseKeyboard-Stattrack

Windows 键盘 / 鼠标 使用统计工具。C++ / Win32 原生实现，单文件 exe，且无运行时依赖。必须以管理员权限运行。

> 此项目参考了**telppa**的**KMCounter**项目并以C++重新实现。仓库地址：https://github.com/telppa/KMCounter

## 功能

- **键盘**：按扫描码统计每个键的按下次数，107 键标准布局，按键下方显示次数，热力图按下次数着色。
- **鼠标 / 数位板**：左键 / 右键 / 中键 / 前进 / 后退 / 滚轮上 / 滚轮下分别计数；移动距离合并为一个数值。
  - 鼠标：`像素 ÷ DPI × 0.0254 = 米`，设置里填 DPI
  - 数位板：`Δ像素 ÷ 映射区域像素 × 板面毫米 ÷ 1000 = 米`，设置里填板面尺寸并选择映射的显示器。经过测试，可以记录`osu!`和绘画。
  - 识别方式：距离由 Raw Input 按**设备**统计 —— 鼠标设备用设备计数 ÷ DPI，数位板用绝对坐标换算板面毫米。
    笔驱动把笔的移动以注入事件送出时，由低层钩子兜底统计，
    归属按 最近 0.8 秒内活动的是否是**设置里已标记为数位板**的设备 判断。
    两条路径用 80 ms 时间闸门互斥，同一段移动不会被算两次。
  - **未标记的数位板按鼠标公式计算**，在设置里勾选后即按板面尺寸换算。
  - 笔尖按下等同于鼠标左键。
- **顶部信息栏**：`键盘敲击` | `鼠标移动` | 两行数值区:`左键`/`右键`/`中键`/`[设置][总计]`，`前进`/`后退`/`滚轮上`/`滚轮下`。
  - 数字下方用暗色小字显示自适应单位。
- **每日视图**：总计、今天、昨天…… 按 ←或↑ 翻上页、→或↓ 翻下页，**到总计页与最早一天会停住**。
- **翻页加速**：
  - 长按方向键：200 ms 后开始连翻，2 秒内由 **1 页/秒** 线性加速到 **20 页/秒**。
  - 连续点击：1~3 次为 1 页，之后每 5 次升一档 **2 → 5 → 10 → 20 页**；一旦停顿或换方向立刻回到 1 页。
  - 此功能参考了`BlueArchive`的改值加速。
- **日历**：点左上角 `总计` 或 `日期` 在按钮下方弹出下拉日历：
  - **日历**显示每日的信息统计和热力图。
  - **月历**显示每月的信息统计和热力图。
  - **年历**显示每年的信息统计和热力图。
  - 每个视图右上角都有`总计`按钮，可一键回到总计页。
  - **今天**用亮色粗框标出。
  - **当前主界面正在预览的日期**用四角框标出。
  - 日历的热力图权重：键盘 60% + 移动距离 20% + 鼠标按键 20%；格子里写`键盘:xxxx`和`鼠标:xxxxM,xxxx`。
- **每天 5:00 换日**：对夜晚工作更友好。可在设置中配置，跨夜自动切换并保存。
- **开机启动**：首次运行需要提供管理员权限，然后自动写入任务计划`MouseKeyboard-Stattrack`，登录时不弹UAC,以最高权限启动，进程再提升为HIGH优先级。
- **托盘常驻**：点击显示界面。
- **右键菜单**：含`回到总计页`、`设置`、`首次使用说明`、`暂停记录`、`开机启动`、`退出`。
- **设备区分**：区分鼠标与数位板
  - `鼠标 N 台 [选择设备…]`：勾选计入统计的设备，默认全勾，取消即不统计
  - `数位板 N 台 [选择设备…]`：勾选后该设备改按板面尺寸换算
  - `列出所有设备`：高级入口，手动纳入未被自动识别到的设备，选中后显示 `其他设备(名称…)`
  - 列表里「未知设备」单独分组；在线白色、离线灰色，**动一下设备名称会变绿 0.2 秒**用于确认身份
  - 多台同类的距离累加；底部状态行显示 `Raw Input 正常：<设备名>` 或「暂无数据」
- **首次运行说明**：首次启动弹窗说明 DPI 与数位板设置，之后可从托盘右键`首次使用说明`再次查看。

## 截图

| 主界面（总计 / 当天） | 日历（日视图） |
| --- | --- |
| ![主界面](docs/screens2/main.png) | ![日历](docs/screens2/calendar-day.png) |

| 月历 | 年历 | 设置 |
| --- | --- | --- |
| ![月历](docs/screens2/calendar-month.png) | ![年历](docs/screens2/calendar-yearlist.png) | ![设置](docs/screens2/settings.png) |

| 设备选择 | 首次运行说明 |
| --- | --- |
| ![设备选择](docs/screens2/device-picker.png) | ![首次运行](docs/screens2/firstrun.png) |

> 截图使用 `tools/seed_data.py` 生成的演示数据。


## 使用

1. 双击 `MouseKeyboard-Stattrack.exe`（会请求管理员权限，必须同意，否则无法捕获游戏内的键鼠）。
2. 数据保存在 **exe 同目录的 `data\`**，设置在同目录 `settings.ini`。
3. 托盘图标右键可打开设置、暂停记录、关闭开机启动。

默认参数：DPI = 800、数位板 = 250 × 150 mm、每天 5:00 换日、历史永久保留。

**请先在设置里改成你自己鼠标的真实 DPI 与数位板有效尺寸，否则移动距离不准确！**

## 构建

### Visual Studio

1. 工程文件： `MouseKeyboard-Stattrack.sln` 。
2. 配置切到 **Release**、平台 **x64**。
3. `Ctrl+Shift+B`或菜单「生成 → 生成解决方案」。
4. 产物：
   - Release： `dist\MouseKeyboard-Stattrack.exe`
   - Debug： `dist\MouseKeyboard-Stattrack-dev.exe` 不需要 UAC，方便调试

清单由 `res\app.rc` 按配置内嵌：Debug 定义 `DEVBUILD` → `app_dev.manifest`，Release → `app.manifest`。项目里已加 `/MANIFEST:NO` 关闭链接器自带的清单，避免资源重复。

### 命令行脚本

```powershell
.\build.ps1          # 发布版：requireAdministrator 清单，输出 dist\MouseKeyboard-Stattrack.exe
.\build.ps1 -Dev     # 调试版：asInvoker 清单，不需要UAC，输出 dist\MouseKeyboard-Stattrack-dev.exe
.\build.ps1 -Clean   # 清理后重建
```

也可以直接用 MSBuild：

```powershell
& "C:\Program Files\Microsoft Visual Studio\2022\*\MSBuild\Current\Bin\MSBuild.exe" `
    MouseKeyboard-Stattrack.sln /p:Configuration=Release /p:Platform=x64 /m
```

## 目录结构

```
src/             源码
  main.cpp       进程入口、托盘、定时器、任务计划
  ui.cpp         顶部信息栏 键盘热力图 翻页加速
  calendar.cpp   日历 / 月历 / 年历
  settings.cpp   设置窗口
  input.cpp      低层键盘与鼠标钩子、Raw Input 分发
  devices.cpp    设备枚举与分类、按设备算距离
  devpicker.cpp  设备选择弹窗
  firstrun.cpp   首次运行说明窗
  store.cpp      按天二进制存储、总计、日索引
  layout.cpp     107 键布局
  theme.cpp/h    配色、热力渐变、自适应文字色、GDI绘制
  autostart.cpp  任务计划注册
res/             图标源、清单、资源脚本
tools/           图标生成、旧数据导入、演示数据、截图生成
docs/screens2/   README 用截图
```

## 数据格式

`data\YYYYMMDD.dat`每日 与 `data\total.dat`总计 ，固定 4192 字节：

```
0   char[4]  "MKST"
4   uint32   版本 2
8   uint32   日期 YYYYMMDD，total 为 0
16  uint64   keys, lb, rb, mb, back, forward, wheelUp, wheelDown
80  double   moveMeters
88  double   保留
96  uint64   kc[512]   // 扫描码 | (扩展位<<8)
```

写入采用临时文件与原子替换，每 15 秒落盘一次，退出时再保存一次。版本 1 的文件仍可读取。

## 旧数据迁移 （从**telppa**的**KMCounter**项目中迁移至此）

```powershell
python tools\import_legacy.py legacy\KMCounter.ini dist\data 400 2560
```

- 旧版没有区分前进/后退（`xbcount` 合并）→ 全部计入 后退 ；滚轮上下合并 → 一半计入上、一半计入下。
- 旧版距离按`屏幕物理宽度`/`像素`计算，此项目按 `scale = 屏幕宽 × 25.4 ÷ (旧屏幕毫米宽 × 新 DPI)` 计算。
- 旧数据里单日约 48 万米的 5 天异常值会自动用正常日中位数替换并打印出来。
- 总计按导入后的日文件重新求和。

## 已知问题

- **笔指针在本程序窗口上方可能不响应**,使用鼠标操作。
- 部分带反作弊 / 独占全屏 Raw Input 的游戏可能屏蔽低层钩子或 Raw Input，此时无法记录。只剩钩子时距离会退回 光标像素 ÷ DPI 算法，设备不再区分。
- 数位板识别依赖 HID Digitizer 设备上报与系统合成的鼠标事件；若驱动只走 WinTab，则无法统计笔的移动，不过可以在设置里使用`全部按数位板尺寸`方案计算，只不过实际以移动范围会不准确。
- 键盘会过滤 `LLKHF_INJECTED`（软件模拟 / 宏不计数）；鼠标与笔不做过滤。
- 同一型号的多台设备或VID/PID相同，会被视为同一台。
- `Pause` 与 `NumLock` 的扫描码在低层钩子里存在歧义，代码按虚拟键纠正。
