#pragma once
#include "common.h"
#include "config.h"

struct Counts {
    uint64_t keys = 0;
    uint64_t lb = 0, rb = 0, mb = 0, x1 = 0, x2 = 0;
    uint64_t wUp = 0, wDn = 0;
    double   mouseM = 0.0, penM = 0.0;
    uint64_t kc[KEY_SLOTS] = {};

    uint64_t clicks() const { return lb + rb + mb + x1 + x2; }
    double   dist() const { return mouseM + penM; }
    void     clear() { std::memset(this, 0, sizeof(*this)); }
};

struct DaySummary {
    uint32_t day = 0;
    uint64_t keys = 0, clicks = 0;
    double   mouseM = 0.0, penM = 0.0;
};

// 只有钩子线程写、主线程读，全部用 relaxed 原子量
struct AtomicCounts {
    std::atomic<uint64_t> keys{0}, lb{0}, rb{0}, mb{0}, x1{0}, x2{0}, wUp{0}, wDn{0};
    std::atomic<double>   mouseM{0.0}, penM{0.0};
    std::atomic<uint64_t> kc[KEY_SLOTS];

    AtomicCounts();
    void Reset();
    Counts Snapshot() const;
};

namespace store {

bool Init();
void Shutdown();
void OnTimer();     // 每秒调用：换日检测 + 定期落盘
void SaveAll();
bool Dirty();       // 是否有未保存数据（粗略：距上次保存有增量）

uint32_t TodayKey();
uint32_t FirstDayKey();
int      DayCount();
const std::map<uint32_t, DaySummary>& Days();

// dayKey == 0 表示总计
bool      GetDay(uint32_t dayKey, Counts& out);
DaySummary Summary(uint32_t dayKey);
DaySummary SummaryRange(uint32_t from, uint32_t to);
DaySummary SummaryAgg(const std::vector<uint32_t>& days);

AtomicCounts& LiveToday();
AtomicCounts& LiveTotal();

void ForceRollover();
void ApplyRetention();
void RebuildTotal();

std::wstring DayFilePath(uint32_t dayKey);

} // namespace store
