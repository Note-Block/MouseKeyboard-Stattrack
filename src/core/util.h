#pragma once
#include "core/common.h"

// ---------- 路径 ----------
std::wstring GetExePath();
std::wstring GetExeDir();
std::wstring GetDataDir();      // <exe dir>\data 目录
std::wstring GetSettingsPath(); // <exe dir>\settings.ini
void EnsureDirectory(const std::wstring& dir);
void EnsureDirectoryDeep(const std::wstring& dir);   // 逐级创建目录

// ---------- 日期（以 startHour 为日界，默认 5 点） ----------
uint32_t DayKeyNow(int startHour);                 // 逻辑日，形如 20261209
uint32_t MakeDayKey(int y, int m, int d);
void     SplitDayKey(uint32_t key, int& y, int& m, int& d);
uint32_t DayKeyAddDays(uint32_t key, int delta);
int      DaysInMonth(int y, int m);
int      WeekdayMon(int y, int m, int d);          // 0=周一
int      DayKeyDiff(uint32_t a, uint32_t b);       // a-b 的天数
int      MonthOfYearKey(uint32_t dayKey);
std::wstring FmtDate(uint32_t key);                // 2026-12-09
std::wstring FmtDateCn(uint32_t key);              // 2026年12月9日
std::wstring FmtWeekdayCn(int dowMon);             // 周一..

// ---------- 数字格式 ----------
std::wstring FmtU64(uint64_t v);                   // 1,234,567
std::wstring FmtPlainU64(uint64_t v);              // 1234567
std::wstring FmtDist(double meters, int decimals); // 1,234.56
std::wstring FmtDouble(double v, int decimals);

// ---------- INI ----------
int          IniGetInt(const std::wstring& file, const wchar_t* sec, const wchar_t* key, int def);
void         IniSetInt(const std::wstring& file, const wchar_t* sec, const wchar_t* key, int val);
std::wstring IniGetStr(const std::wstring& file, const wchar_t* sec, const wchar_t* key, const wchar_t* def);
void         IniSetStr(const std::wstring& file, const wchar_t* sec, const wchar_t* key, const std::wstring& val);

// ---------- 窗口 ----------
// 由客户区尺寸算外框尺寸（用于带 WS_THICKFRAME 阴影边框的窗口）
SIZE OuterSizeForClient(int w, int h, DWORD style, int dpi);

// ---------- 其它 ----------
bool   FileExists(const std::wstring& path);
uint64_t NowMs();
void   RunHidden(const std::wstring& cmd, DWORD* exitCode, int timeoutMs = 8000);
std::wstring ExeDirOfModule();
int  DpiOf(HWND hwnd);

// 窗口矩形是否基本落在某个显示器上（至少 minW x minH 可见），用于校验保存的窗口位置
bool IsRectMostlyOnScreen(const RECT& rc, int minW = 160, int minH = 60);
