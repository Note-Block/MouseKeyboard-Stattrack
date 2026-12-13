#pragma once
#include "core/common.h"

// 设备识别：把 Raw Input 的设备整理成「鼠标 / 数位板 / 未知」，并负责距离换算
namespace devices {

enum class Kind { Mouse, Digitizer, Unknown };

struct Entry {
    std::wstring key;        // 稳定键
    std::wstring name;       // 显示名
    std::wstring vid;        // "VID_056A&PID_0374" 形式，可能为空
    Kind         kind = Kind::Unknown;
    bool         isTablet = false;  // 用户标记为数位板
    bool         excluded = false;  // 用户在鼠标列表里取消勾选 = 不统计
    bool         manual = false;    // 通过“列出所有设备”手动加入
    bool         online = false;    // 当前是否在线
    bool         hasMovement = false;
    uint64_t     lastTick = 0;      // 最近一次产生移动事件的时刻
};

void Init();                      // 启动时：读设置 + 枚举（主线程）
void SetNotifyWindow(HWND h);     // 热插拔时通知哪个窗口
void RequestRefresh();            // 任意线程可调用：投递到主线程刷新
void Refresh();                   // 重新枚举设备，保留离线条目
void Save();                      // 把用户选择写回 settings.ini

std::vector<Entry> Snapshot();    // 指针类设备
std::vector<Entry> SnapshotAll(); // 所有 Raw Input 设备

void SetTablet(const std::wstring& key, bool on);
void SetExcluded(const std::wstring& key, bool on);
void SetManual(const std::wstring& key, bool on);

int CountTablet();
int CountMouse();

// 输入线程调用
void HandleRawMouse(HANDLE hDevice, USHORT usFlags, LONG dx, LONG dy);
void HandleRawHid(HANDLE hDevice);
void SetMapSize(int w, int h);   // 绝对坐标归一化用的映射区域像素尺寸
uint64_t LastRawTick();
bool     RawMatchedEver();      // 是否成功匹配到过物理设备
std::wstring LastActiveName();  // 最近一次产生移动的设备名
bool     AnyTabletActive(uint64_t withinMs);

} // namespace devices
