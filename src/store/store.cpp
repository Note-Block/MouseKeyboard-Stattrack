#include "store/store.h"
#include "core/util.h"

// ---------------------------------------------------------------------------
//  文件格式（每天一个文件，固定大小 4192 字节）
//    v2 头部 96 字节：
//      [0]  magic "MKST"    [4] version=2   [8] dayKey   [12] reserved
//      [16] keys, lb, rb, mb, back, forward, wheelUp, wheelDown   （8×u64）
//      [80] moveM (double) [88] reserved2 (double)
//    [96..]  512 个 uint64 键位计数
//    兼容读取 v1（两个 double 分别为鼠标/数位板距离，合并求和）
// ---------------------------------------------------------------------------
namespace {

constexpr char     MAGIC[4] = {'M', 'K', 'S', 'T'};
constexpr uint32_t FILE_VERSION = 2;
constexpr size_t   kHeaderSize = 96;

#pragma pack(push, 1)
struct DiskHeaderV2 {
    char     magic[4];
    uint32_t version;
    uint32_t dayKey;
    uint32_t reserved;
    uint64_t keys, lb, rb, mb, back, forward, wUp, wDn;
    double   moveM;
    double   reserved2;
};
struct DiskHeaderV1 {
    char     magic[4];
    uint32_t version;
    uint32_t dayKey;
    uint32_t reserved;
    uint64_t keys, lb, rb, mb, x1, x2, wUp, wDn;
    double   mouseM, penM;
};
#pragma pack(pop)
static_assert(sizeof(DiskHeaderV2) == kHeaderSize, "header layout v2");
static_assert(sizeof(DiskHeaderV1) == kHeaderSize, "header layout v1");

AtomicCounts g_liveToday;
AtomicCounts g_liveTotal;

std::map<uint32_t, DaySummary> g_index;
std::unordered_map<uint32_t, Counts> g_cache;
uint32_t g_today = 0;
uint64_t g_lastSave = 0;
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
    DiskHeaderV2 h = {};
    std::memcpy(h.magic, MAGIC, 4);
    h.version = FILE_VERSION;
    h.dayKey = dayKey;
    h.keys = c.keys;
    h.lb = c.lb; h.rb = c.rb; h.mb = c.mb; h.back = c.back; h.forward = c.forward;
    h.wUp = c.wUp; h.wDn = c.wDn;
    h.moveM = c.moveM;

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

// 读取头部并按版本兼容，返回 false 表示非法文件
bool ReadHeaderAny(const std::wstring& path, DiskHeaderV2& out) {
    DiskHeaderV1 v1 = {};
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    size_t got = fread(&v1, sizeof(v1), 1, f);
    fclose(f);
    if (got != 1 || std::memcmp(v1.magic, MAGIC, 4) != 0) return false;
    if (v1.version == 1) {
        out.magic[0] = 'M'; out.magic[1] = 'K'; out.magic[2] = 'S'; out.magic[3] = 'T';
        out.version = 1;
        out.dayKey = v1.dayKey;
        out.reserved = v1.reserved;
        out.keys = v1.keys; out.lb = v1.lb; out.rb = v1.rb; out.mb = v1.mb;
        out.back = v1.x1; out.forward = v1.x2;
        out.wUp = v1.wUp; out.wDn = v1.wDn;
        out.moveM = v1.mouseM + v1.penM;
        out.reserved2 = 0;
        return true;
    }
    if (v1.version != FILE_VERSION) return false;
    DiskHeaderV2 v2 = {};
    f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    bool ok = fread(&v2, sizeof(v2), 1, f) == 1;
    fclose(f);
    if (!ok) return false;
    out = v2;
    return true;
}

bool ReadCounts(const std::wstring& path, Counts& c) {
    DiskHeaderV2 h = {};
    if (!ReadHeaderAny(path, h)) return false;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    fseek(f, (long)kHeaderSize, SEEK_SET);
    bool ok = fread(c.kc, sizeof(c.kc), 1, f) == 1;
    fclose(f);
    if (!ok) return false;
    c.keys = h.keys;
    c.lb = h.lb; c.rb = h.rb; c.mb = h.mb; c.back = h.back; c.forward = h.forward;
    c.wUp = h.wUp; c.wDn = h.wDn;
    c.moveM = h.moveM;
    return true;
}

void UpdateIndexFromCounts(uint32_t dayKey, const Counts& c) {
    DaySummary s;
    s.day = dayKey;
    s.keys = c.keys;
    s.clicks = c.clicks();
    s.moveM = c.moveM;
    g_index[dayKey] = s;
}

} // namespace

AtomicCounts::AtomicCounts() {
    for (auto& a : kc) a.store(0, std::memory_order_relaxed);
}

void AtomicCounts::Reset() {
    keys.store(0, std::memory_order_relaxed);
    lb.store(0, std::memory_order_relaxed);
    rb.store(0, std::memory_order_relaxed);
    mb.store(0, std::memory_order_relaxed);
    back.store(0, std::memory_order_relaxed);
    forward.store(0, std::memory_order_relaxed);
    wUp.store(0, std::memory_order_relaxed);
    wDn.store(0, std::memory_order_relaxed);
    moveM.store(0.0, std::memory_order_relaxed);
    for (auto& a : kc) a.store(0, std::memory_order_relaxed);
}

Counts AtomicCounts::Snapshot() const {
    Counts c;
    c.keys = keys.load(std::memory_order_relaxed);
    c.lb = lb.load(std::memory_order_relaxed);
    c.rb = rb.load(std::memory_order_relaxed);
    c.mb = mb.load(std::memory_order_relaxed);
    c.back = back.load(std::memory_order_relaxed);
    c.forward = forward.load(std::memory_order_relaxed);
    c.wUp = wUp.load(std::memory_order_relaxed);
    c.wDn = wDn.load(std::memory_order_relaxed);
    c.moveM = moveM.load(std::memory_order_relaxed);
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
    a.back.store(c.back);
    a.forward.store(c.forward);
    a.wUp.store(c.wUp);
    a.wDn.store(c.wDn);
    a.moveM.store(c.moveM);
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
        if (name.size() != 12) continue;
        if (name.compare(8, 4, L".dat") != 0) continue;
        bool digits = true;
        for (int i = 0; i < 8; ++i)
            if (name[i] < L'0' || name[i] > L'9') digits = false;
        if (!digits) continue;
        uint32_t key = (uint32_t)wcstoul(name.substr(0, 8).c_str(), nullptr, 10);
        DiskHeaderV2 hd = {};
        if (!ReadHeaderAny(GetDataDir() + L"\\" + name, hd)) continue;
        DaySummary s;
        s.day = key;
        s.keys = hd.keys;
        s.clicks = hd.lb + hd.rb + hd.mb + hd.back + hd.forward;
        s.moveM = hd.moveM;
        g_index[key] = s;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static void SumInto(Counts& total, const Counts& c) {
    total.keys += c.keys;
    total.lb += c.lb; total.rb += c.rb; total.mb += c.mb;
    total.back += c.back; total.forward += c.forward;
    total.wUp += c.wUp; total.wDn += c.wDn;
    total.moveM += c.moveM;
    for (int i = 0; i < KEY_SLOTS; ++i) total.kc[i] += c.kc[i];
}

bool Init() {
    EnsureDirectory(GetDataDir());
    g_inited = true;
    ScanIndex();
    g_today = DayKeyNow(g_cfg.dayStartHour);

    g_liveToday.Reset();
    Counts todayCounts;
    if (ReadCounts(FilePathFor(g_today), todayCounts)) LoadInto(g_liveToday, todayCounts);

    g_liveTotal.Reset();
    Counts total;
    if (ReadCounts(FilePathFor(0), total)) {
        LoadInto(g_liveTotal, total);
    } else if (!g_index.empty()) {
        for (const auto& kv : g_index) {
            Counts c;
            if (ReadCounts(FilePathFor(kv.first), c)) SumInto(total, c);
        }
        LoadInto(g_liveTotal, total);
        WriteCounts(FilePathFor(0), 0, total);
    }
    LogLine(L"store init: today=%u days=%d totalKeys=%llu totalMove=%.1f", g_today,
            (int)g_index.size(), (unsigned long long)g_liveTotal.Snapshot().keys,
            g_liveTotal.Snapshot().moveM);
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
        s.moveM = c.moveM;
        return s;
    }
    if (dayKey == g_today) {
        Counts c = g_liveToday.Snapshot();
        s.keys = c.keys;
        s.clicks = c.clicks();
        s.moveM = c.moveM;
        return s;
    }
    auto it = g_index.find(dayKey);
    if (it != g_index.end()) return it->second;
    return s;
}

DaySummary SummaryRange(uint32_t from, uint32_t to) {
    DaySummary s;
    if (DayKeyDiff(from, to) > 0) std::swap(from, to);
    for (auto it = g_index.lower_bound(from); it != g_index.end() && it->first <= to; ++it) {
        if (it->first == g_today) continue;
        s.keys += it->second.keys;
        s.clicks += it->second.clicks;
        s.moveM += it->second.moveM;
    }
    if (DayKeyDiff(g_today, from) >= 0 && DayKeyDiff(to, g_today) >= 0) {
        DaySummary t = Summary(g_today);
        s.keys += t.keys;
        s.clicks += t.clicks;
        s.moveM += t.moveM;
    }
    return s;
}

DaySummary SummaryAgg(const std::vector<uint32_t>& days) {
    DaySummary s;
    for (uint32_t d : days) {
        DaySummary t = Summary(d);
        s.keys += t.keys;
        s.clicks += t.clicks;
        s.moveM += t.moveM;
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
        if (ReadCounts(FilePathFor(kv.first), c)) SumInto(total, c);
    }
    Counts live = g_liveToday.Snapshot();
    SumInto(total, live);
    LoadInto(g_liveTotal, total);
    WriteCounts(FilePathFor(0), 0, total);
    LogLine(L"rebuild total: keys=%llu", (unsigned long long)total.keys);
}

} // namespace store
