#pragma once
#include "core/common.h"

// 主窗口模块化布局：
//   - 元素按 100% 逻辑尺寸 + 相对缩放描述，坐标原点在布局内容中心
//   - 实际窗口内容区 = 所有元素包围盒 + 外边距
namespace panelayout {

enum Type { kData = 0, kKeyboard = 1, kMouse = 2, kTypeCount = 3 };
// 键盘热力图变种
enum KeyboardVariant { kKbWithToggle = 0, kKbPlain = 1 };
// 鼠标热力图变种
enum MouseVariant { kMouseSwitch = 0, kMouseMove = 1, kMouseClick = 2 };

constexpr double kMargin = 18.0;
constexpr double kFrame = 5.0;   // 每个元素隐形外框 5px，元素之间至少留 10px
constexpr double kMinScale = 0.10;
constexpr double kMaxScale = 3.0;

struct Module {
    int    type = kData;
    int    variant = 0;
    double x = 0, y = 0;          // 左上角（布局坐标，100% 逻辑像素）
    double sx = 1.0, sy = 1.0;    // 相对默认尺寸的缩放
    // 运行时状态（不保存）
    double zoom = 1.0;
    double offx = 0.0, offy = 0.0;
    bool   lock = true;           // 编辑器中锁定宽高比
};

struct Box { double left = 0, top = 0, right = 0, bottom = 0; };

// 布局预设：命名保存的一套布局
struct Preset {
    std::wstring name;
    std::vector<Module> items;
};

void BaseSize(int type, double& w, double& h);   // 100% 时的逻辑尺寸
std::vector<Module>& Items();
std::vector<Module> DefaultLayout();
void Load();
void Save();
const wchar_t* TypeName(int type);
int  VariantCount(int type);                     // 0 表示没有变种
const wchar_t* VariantName(int type, int variant);
int  DefaultVariant(int type);
bool RectOf(const Module& m, Box& out);
bool FrameOf(const Module& m, Box& out);        // 含 5px 隐形外框
Box  ContentBox();                               // 所有元素包围盒 + 外边距
bool AnyOverlap(const std::vector<Module>& items);

std::vector<Preset>& Presets();
std::vector<Preset> DefaultPresets();   // 默认布局、双鼠标
bool IsDefaultPresetName(const std::wstring& name);   // 内置默认预设，不可覆盖或删除
void LoadPresets();
void SavePresets();

} // namespace panelayout
