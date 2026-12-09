#include "store.h"
#include "util.h"

// ---------------------------------------------------------------------------
//  文件格式（每天一个文件，固定大小）
//    [0..95]   头部：magic/version/dayKey/8 个标量/2 个距离
//    [96..]    512 个 uint64 键位计数
// ---------------------------------------------------------------------------
namespace {

constexpr char     MAGIC[4] = {'M', 'K', 'S', 'T'};
constexpr uint32_t FILE_VERSION = 1;
constexpr size_t   kHeaderSize = 96;

#pragma pack(push, 1)
struct DiskHeader {
    char     magic[4];
    uint32_t version;
    uint32_t dayKey;
    uint32_t reserved;
    uint64_t keys, lb, rb, mb, x1, x2, wUp, wDn;
    double   mouseM, penM;
};
#pragma pack(pop)
static_assert(sizeof(DiskHeader) == kHeaderSize, "header layout");

AtomicCounts g_liveToday;
AtomicCounts g_liveTotal;

std::map<uint32_t, DaySummary> g_index;       // 只含磁盘上已保存的天
std::unordered_map<uint32_t, Counts> g_cache; // 按需加载的整日数据
uint32_t g_today = 0;
uint64_t g_lastSave = 0;
uint64_t g_lastSignature = 0;
bool     g_inited = false;

std::wstring FilePathFor(uint32_t dayKey) {
    wchar_t name[64];
    if (dayKey == 0)
        swprintf_s(name, L"total.dat");
    else {
        int y, m, d;
        SplitDayKey(dayKey, y, m, d);
        swprintf_s(name, L"%04d%02d%02d.dat", y, m, d);
    }
    return GetDataDir() + L"\\" + name;
}

bool WriteCounts(const std::wstring& path, uint32_t dayKey, const Counts& c) {
    DiskHeader h = {};
    std::memcpy(h.magic, MAGIC, 4);
    h.version = FILE_VERSION;
    h.dayKey = dayKey;
    h.keys = c.keys; h.lb = c.lb; h.rb = c.rb; h.mb = c.mb; h.x1 = c.x1; h.x2 = c.x2;
    h.wUp = c.wUp; h.wDn = c.wDn;
    h.mouseM = c.mouseM; h.penM = c.penM;

    const std::wstring tmp = path + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) return false;
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1 && fwrite(c.kc, sizeof(c.kc), 1, f) == 1;
    fclose(f);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool ReadHeader(const std::wstring& path, DiskHeader& h) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    bool ok = fread(&h, sizeof(h), 1, f) == 1 && std::memcmp(h.magic, MAGIC, 4) == 0 &&
              h.version == FILE_VERSION;
    fclose(f);
    return ok;
}

bool ReadCounts(const std::wstring& path, Counts& c) {
    DiskHeader h = {};
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    bool ok = fread(&h, sizeof(h), 1, f) == 1 && std::memcmp(h.magic, MAGIC, 4) == 0 &&
              h.version == FILE_VERSION;
    if (ok) ok = fread(c.kc, sizeof(c.kc), 1, f) == 1;
    fclose(f);
    if (!ok) return false;
    c.keys = h.keys; c.lb = h.lb; c.rb = h.rb; c.mb = h.mb; c.x1 = h.x1; c.x2 = h.x2;
    c.wUp = h.wUp; c.wDn = h.wDn;
    c.mouseM = h.mouseM; c.penM = h.penM;
    return true;
}

void UpdateIndexFromCounts(uint32_t dayKey, const Counts& c) {
    DaySummary s;
    s.day = dayKey;
    s.keys = c.keys;
    s.clicks = c.clicks();
    s.mouseM = c.mouseM;
    s.penM = c.penM;
    g_index[dayKey] = s;
}

Counts SnapshotLive(const AtomicCounts& a) { return a.Snapshot(); }

} // namespace

AtomicCounts::AtomicCounts() {
    for (auto& a : kc) a.store(0, std::memory_order_relaxed);
}

void AtomicCounts::Reset() {
    keys.store(0, std::memory_order_relaxed);
    lb.store(0, std::memory_order_relaxed);
    rb.store(0, std::memory_order_relaxed);
    mb.store(0, std::memory_order_relaxed);
    x1.store(0, std::memory_order_relaxed);
    x2.store(0, std::memory_order_relaxed);
    wUp.store(0, std::memory_order_relaxed);
    wDn.store(0, std::memory_order_relaxed);
    mouseM.store(0.0, std::memory_order_relaxed);
    penM.store(0.0, std::memory_order_relaxed);
    for (auto& a : kc) a.store(0, std::memory_order_relaxed);
}

Counts AtomicCounts::Snapshot() const {
    Counts c;
    c.keys = keys.load(std::memory_order_relaxed);
    c.lb = lb.load(std::memory_order_relaxed);
    c.rb = rb.load(std::memory_order_relaxed);
    c.mb = mb.load(std::memory_order_relaxed);
    c.x1 = x1.load(std::memory_order_relaxed);
    c.x2 = x2.load(std::memory_order_relaxed);
    c.wUp = wUp.load(std::memory_order_relaxed);
    c.wDn = wDn.load(std::memory_order_relaxed);
    c.mouseM = mouseM.load(std::memory_order_relaxed);
    c.penM = penM.load(std::memory_order_relaxed);
    for (int i = 0; i < KEY_SLOTS; ++i) c.kc[i] = kc[i].load(std::memory_order_relaxed);
    return c;
}

namespace store {

std::wstring DayFilePath(uint32_t dayKey) { return FilePathFor(dayKey); }

AtomicCounts& LiveToday() { return g_liveToday; }
AtomicCounts& LiveTotal() { return g_liveTotal; }
uint32_t TodayKey() { return g_today; }
const std::map<uint32_t, DaySummary>& Days() { return g_index; }

uint32_t FirstDayKey() {
    if (g_index.empty()) return g_today;
    return g_index.begin()->first;
}

int DayCount() { return (int)g_index.size(); }

static void LoadInto(AtomicCounts& a, const Counts& c) {
    a.keys.store(c.keys);
    a.lb.store(c.lb);
    a.rb.store(c.rb);
    a.mb.store(c.mb);
    a.x1.store(c.x1);
    a.x2.store(c.x2);
    a.wUp.store(c.wUp);
    a.wDn.store(c.wDn);
    a.mouseM.store(c.mouseM);
    a.penM.store(c.penM);
    for (int i = 0; i < KEY_SLOTS; ++i) a.kc[i].store(c.kc[i]);
}

static void ScanIndex() {
    g_index.clear();
    std::wstring pattern = GetDataDir() + L"\\*.dat";
    WIN32_FIND_DATAW fd = {};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name = fd.cFileName;
        if (name.size() != 12) continue; // YYYYMMDD.dat
        if (name.compare(8, 4, L".dat") != 0) continue;
        bool digits = true;
        for (int i = 0; i < 8; ++i)
            if (name[i] < L'0' || name[i] > L'9') digits = false;
        if (!digits) continue;
        uint32_t key = (uint32_t)wcstoul(name.substr(0, 8).c_str(), nullptr, 10);
        DiskHeader hd = {};
        if (!ReadHeader(GetDataDir() + L"\\" + name, hd)) continue;
        DaySummary s;
        s.day = key;
        s.keys = hd.keys;
        s.clicks = hd.lb + hd.rb + hd.mb + hd.x1 + hd.x2;
        s.mouseM = hd.mouseM;
        s.penM = hd.penM;
        g_index[key] = s;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

bool Init() {
    EnsureDirectory(GetDataDir());
    g_inited = true;
    ScanIndex();
    g_today = DayKeyNow(g_cfg.dayStartHour);

    g_liveToday.Reset();
    Counts todayCounts;
    if (ReadCounts(FilePathFor(g_today), todayCounts)) LoadInto(g_liveToday, todayCounts);

    // 总计：优先读 total.dat，否则由所有日文件重建
    g_liveTotal.Reset();
    Counts total;
    if (ReadCounts(FilePathFor(0), total)) {
        LoadInto(g_liveTotal, total);
    } else if (!g_index.empty()) {
        for (const auto& kv : g_index) {
            Counts c;
            if (ReadCounts(FilePathFor(kv.first), c)) {
                total.keys += c.keys;
                total.lb += c.lb; total.rb += c.rb; total.mb += c.mb;
                total.x1 += c.x1; total.x2 += c.x2;
                total.wUp += c.wUp; total.wDn += c.wDn;
                total.mouseM += c.mouseM;
                total.penM += c.penM;
                for (int i = 0; i < KEY_SLOTS; ++i) total.kc[i] += c.kc[i];
            }
        }
        LoadInto(g_liveTotal, total);
        WriteCounts(FilePathFor(0), 0, total);
    }
    LogLine(L"store init: today=%u days=%d totalKeys=%llu", g_today, (int)g_index.size(),
            (unsigned long long)SnapshotLive(g_liveTotal).keys);
    ApplyRetention();
    g_lastSave = NowMs();
    return true;
}

void Shutdown() {
    if (!g_inited) return;
    SaveAll();
}

void SaveAll() {
    if (!g_inited) return;
    Counts today = g_liveToday.Snapshot();
    WriteCounts(FilePathFor(g_today), g_today, today);
    UpdateIndexFromCounts(g_today, today);
    Counts total = g_liveTotal.Snapshot();
    WriteCounts(FilePathFor(0), 0, total);
    g_cache.erase(g_today);
    g_lastSave = NowMs();
}

bool Dirty() { return NowMs() - g_lastSave > 2000; }

static void Rollover() {
    Counts today = g_liveToday.Snapshot();
    WriteCounts(FilePathFor(g_today), g_today, today);
    UpdateIndexFromCounts(g_today, today);

    uint32_t next = DayKeyNow(g_cfg.dayStartHour);
    if (next == g_today) return;
    LogLine(L"rollover %u -> %u", g_today, next);
    g_cache.erase(g_today);
    g_today = next;
    g_liveToday.Reset();
    Counts c;
    if (ReadCounts(FilePathFor(g_today), c)) LoadInto(g_liveToday, c);
    ApplyRetention();
}

void ForceRollover() { Rollover(); }

void OnTimer() {
    if (!g_inited) return;
    uint32_t cur = DayKeyNow(g_cfg.dayStartHour);
    if (cur != g_today) {
        Rollover();
        if (HWND w = FindWindowW(APP_CLASS_MAIN, nullptr)) PostMessageW(w, WM_APP_ROLLOVER, 0, 0);
    }
    // 定期落盘（15 秒）
    if (NowMs() - g_lastSave >= 15000) SaveAll();
}

bool GetDay(uint32_t dayKey, Counts& out) {
    if (dayKey == 0) {
        out = g_liveTotal.Snapshot();
        return true;
    }
    if (dayKey == g_today) {
        out = g_liveToday.Snapshot();
        return true;
    }
    auto it = g_cache.find(dayKey);
    if (it != g_cache.end()) {
        out = it->second;
        return true;
    }
    Counts c;
    if (!ReadCounts(FilePathFor(dayKey), c)) return false;
    out = c;
    if (g_cache.size() > 64) g_cache.clear();
    g_cache[dayKey] = c;
    return true;
}

DaySummary Summary(uint32_t dayKey) {
    DaySummary s;
    s.day = dayKey;
    if (dayKey == 0) {
        Counts c = g_liveTotal.Snapshot();
        s.keys = c.keys;
        s.clicks = c.clicks();
        s.mouseM = c.mouseM;
        s.penM = c.penM;
        return s;
    }
    if (dayKey == g_today) {
        Counts c = g_liveToday.Snapshot();
        s.keys = c.keys;
        s.clicks = c.clicks();
        s.mouseM = c.mouseM;
        s.penM = c.penM;
        return s;
    }
    auto it = g_index.find(dayKey);
    if (it != g_index.end()) return it->second;
    return s;
}

DaySummary SummaryRange(uint32_t from, uint32_t to) {
    DaySummary s;
    if (DayKeyDiff(from, to) > 0) std::swap(from, to);
    // 先查索引区间（跳过今天），再补今天
    for (auto it = g_index.lower_bound(from); it != g_index.end() && it->first <= to; ++it) {
        if (it->first == g_today) continue;
        s.keys += it->second.keys;
        s.clicks += it->second.clicks;
        s.mouseM += it->second.mouseM;
        s.penM += it->second.penM;
    }
    if (DayKeyDiff(g_today, from) >= 0 && DayKeyDiff(to, g_today) >= 0) {
        DaySummary t = Summary(g_today);
        s.keys += t.keys;
        s.clicks += t.clicks;
        s.mouseM += t.mouseM;
        s.penM += t.penM;
    }
    return s;
}

DaySummary SummaryAgg(const std::vector<uint32_t>& days) {
    DaySummary s;
    for (uint32_t d : days) {
        DaySummary t = Summary(d);
        s.keys += t.keys;
        s.clicks += t.clicks;
        s.mouseM += t.mouseM;
        s.penM += t.penM;
    }
    return s;
}

void ApplyRetention() {
    if (g_cfg.retentionDays <= 0) return;
    uint32_t oldest = DayKeyAddDays(g_today, -g_cfg.retentionDays);
    std::vector<uint32_t> drop;
    for (const auto& kv : g_index) {
        if (kv.first < oldest) drop.push_back(kv.first);
    }
    for (uint32_t d : drop) {
        DeleteFileW(FilePathFor(d).c_str());
        g_index.erase(d);
        g_cache.erase(d);
    }
    if (!drop.empty()) LogLine(L"retention: removed %d day(s)", (int)drop.size());
}

void RebuildTotal() {
    Counts total;
    for (const auto& kv : g_index) {
        Counts c;
        if (ReadCounts(FilePathFor(kv.first), c)) {
            total.keys += c.keys;
            total.lb += c.lb; total.rb += c.rb; total.mb += c.mb;
            total.x1 += c.x1; total.x2 += c.x2;
            total.wUp += c.wUp; total.wDn += c.wDn;
            total.mouseM += c.mouseM;
            total.penM += c.penM;
            for (int i = 0; i < KEY_SLOTS; ++i) total.kc[i] += c.kc[i];
        }
    }
    // 加上今天尚未落盘的实时增量
    Counts live = g_liveToday.Snapshot();
    total.keys += live.keys;
    total.lb += live.lb; total.rb += live.rb; total.mb += live.mb;
    total.x1 += live.x1; total.x2 += live.x2;
    total.wUp += live.wUp; total.wDn += live.wDn;
    total.mouseM += live.mouseM;
    total.penM += live.penM;
    for (int i = 0; i < KEY_SLOTS; ++i) total.kc[i] += live.kc[i];
    LoadInto(g_liveTotal, total);
    WriteCounts(FilePathFor(0), 0, total);
    LogLine(L"rebuild total: keys=%llu", (unsigned long long)total.keys);
}

} // namespace store
