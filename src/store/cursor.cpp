#include "store/cursor.h"

#include "core/config.h"
#include "core/util.h"

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

// ---------------------------------------------------------------------------
//  光标热力图数据文件（data\光标\YYYY\MM\YYYYMMDD.dat，总计 data\光标\total.dat）
//    头部 40 字节：
//      [0]  magic "MKCH"   [4] version=1   [8] cellPx=4   [12] dayKey(0=总计)
//      兼容读取 version=2 / cellPx=2 的网格（2×2 合并回 4px）
//      [16] originX, originY（记录空间原点：主显示器左上角，物理像素）
//      [24] gridW, gridH   [32] reserved[2]
//    [40..] 点击网格 RLE、移动网格 RLE（varint：runLen, value 交替）
// ---------------------------------------------------------------------------
namespace cursorstore {
namespace {

constexpr char     MAGIC[4] = {'M', 'K', 'C', 'H'};
constexpr uint32_t FILE_VERSION = 1;
constexpr int      kCellPx = 4;
constexpr size_t   kHeaderSize = 40;
constexpr size_t   kMaxCells = 64u * 1024u * 1024u;   // 防御性上限
constexpr size_t   kCacheLimit = 4;                   // 历史日缓存数量

#pragma pack(push, 1)
struct Header {
    char     magic[4];
    uint32_t version;
    uint32_t cellPx;
    uint32_t dayKey;
    int32_t  originX, originY;
    uint32_t gridW, gridH;
    uint32_t reserved[2];
};
#pragma pack(pop)
static_assert(sizeof(Header) == kHeaderSize, "cursor header size");

struct Space {
    int originX = 0, originY = 0;
    int w = 0, h = 0;
    std::vector<uint32_t> click, move;
    bool empty() const { return w <= 0 || h <= 0; }
};

Space g_today, g_total;
std::map<uint32_t, Space> g_cache;   // 历史日缓存
uint32_t g_todayKey = 0;
uint64_t g_stamp = 0;
uint64_t g_lastSave = 0;
bool     g_inited = false;

// ---------------------------------------------------------------- 历史日异步加载
// 翻页时不在 UI 线程读盘：GetView 没命中就发起后台读取并立刻返回 false，
// 读完后通过 WM_APP_CURSOR_READY 通知界面重绘。读不出来的日期直接放弃，
// 不影响翻页，也不会反复重试。
std::atomic<HWND> g_notifyHwnd{nullptr};
std::mutex g_loadMx;
std::condition_variable g_loadCv;
std::deque<uint32_t> g_loadQueue;
std::set<uint32_t> g_loadPending;   // 排队或正在读的日期
std::set<uint32_t> g_loadFailed;    // 读失败的日期
std::map<uint32_t, Space> g_loadReady;   // 后台已读好、等 UI 线程取走
bool g_loadStop = false;
std::thread g_loadThread;

// ---------------------------------------------------------------- 基础工具
int FloorDiv(int a, int b) {
    int q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

int AlignDown(int v) { return FloorDiv(v, kCellPx) * kCellPx; }

std::wstring CursorDir() { return GetDataDir() + L"\\光标"; }

std::wstring DayPath(uint32_t dayKey) {
    if (dayKey == 0) return CursorDir() + L"\\total.dat";
    int y, m, d;
    SplitDayKey(dayKey, y, m, d);
    wchar_t buf[96];
    swprintf_s(buf, L"%ls\\%04d\\%02d\\%04d%02d%02d.dat", CursorDir().c_str(), y, m, y, m, d);
    return buf;
}

RECT PrimaryMonitorRect() {
    MONITORINFO mi = {sizeof(mi)};
    HMONITOR pm = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (pm) GetMonitorInfoW(pm, &mi);
    return mi.rcMonitor;
}

struct RectAcc {
    RECT r{};
    bool init = false;
};
BOOL CALLBACK MonitorUnionProc(HMONITOR h, HDC, LPRECT, LPARAM lp) {
    auto* acc = (RectAcc*)lp;
    MONITORINFO mi = {sizeof(mi)};
    if (h && GetMonitorInfoW(h, &mi)) {
        const RECT& m = mi.rcMonitor;
        if (!acc->init) {
            acc->r = m;
            acc->init = true;
        } else {
            acc->r.left = std::min(acc->r.left, m.left);
            acc->r.top = std::min(acc->r.top, m.top);
            acc->r.right = std::max(acc->r.right, m.right);
            acc->r.bottom = std::max(acc->r.bottom, m.bottom);
        }
    }
    return TRUE;
}
RECT UnionOfMonitors() {
    RectAcc a;
    EnumDisplayMonitors(nullptr, nullptr, MonitorUnionProc, (LPARAM)&a);
    return a.init ? a.r : PrimaryMonitorRect();
}

// 把记录空间扩展到至少覆盖给定格范围（格坐标相对当前原点，可为负）
void ExpandTo(Space& s, int x0, int y0, int x1, int y1) {
    if (s.empty()) return;
    if (x0 >= 0 && y0 >= 0 && x1 < s.w && y1 < s.h) return;
    const int margin = 16;   // 留余量，减少反复扩容
    int nx0 = std::min(0, x0) - margin;
    int ny0 = std::min(0, y0) - margin;
    int nx1 = std::max(s.w - 1, x1) + margin;
    int ny1 = std::max(s.h - 1, y1) + margin;
    int nw = nx1 - nx0 + 1;
    int nh = ny1 - ny0 + 1;
    std::vector<uint32_t> nc((size_t)nw * nh, 0), nm((size_t)nw * nh, 0);
    for (int y = 0; y < s.h; ++y) {
        size_t dst = (size_t)(y - ny0) * nw + (size_t)(-nx0);
        memcpy(&nc[dst], &s.click[(size_t)y * s.w], (size_t)s.w * sizeof(uint32_t));
        memcpy(&nm[dst], &s.move[(size_t)y * s.w], (size_t)s.w * sizeof(uint32_t));
    }
    s.originX += nx0 * kCellPx;
    s.originY += ny0 * kCellPx;
    s.w = nw;
    s.h = nh;
    s.click.swap(nc);
    s.move.swap(nm);
}

void CoverRect(Space& s, const RECT& vr) {
    int x0 = FloorDiv(vr.left - s.originX, kCellPx);
    int y0 = FloorDiv(vr.top - s.originY, kCellPx);
    int x1 = FloorDiv(vr.right - 1 - s.originX, kCellPx);
    int y1 = FloorDiv(vr.bottom - 1 - s.originY, kCellPx);
    ExpandTo(s, x0, y0, x1, y1);
}

// 全局记录原点：首次运行取主显示器左上角并写入 settings.ini，之后一直沿用
std::pair<int, int> GlobalOrigin() {
    const std::wstring sp = GetSettingsPath();
    int x = IniGetInt(sp, L"cursorheat", L"origin_x", INT_MIN);
    int y = IniGetInt(sp, L"cursorheat", L"origin_y", INT_MIN);
    if (x == INT_MIN || y == INT_MIN) {
        const RECT pr = PrimaryMonitorRect();
        x = AlignDown(pr.left);
        y = AlignDown(pr.top);
        IniSetInt(sp, L"cursorheat", L"origin_x", x);
        IniSetInt(sp, L"cursorheat", L"origin_y", y);
    }
    return {x, y};
}

// 以全局原点为锚点、覆盖所有显示器的初始空间
Space MakeInitialSpace() {
    Space s;
    auto o = GlobalOrigin();
    s.originX = o.first;
    s.originY = o.second;
    s.w = 1;
    s.h = 1;
    s.click.assign(1, 0);
    s.move.assign(1, 0);
    CoverRect(s, UnionOfMonitors());
    return s;
}

// ---------------------------------------------------------------- 变长整数
void PutVar(std::vector<uint8_t>& out, uint32_t v) {
    while (v >= 0x80) {
        out.push_back((uint8_t)(v | 0x80));
        v >>= 7;
    }
    out.push_back((uint8_t)v);
}

bool GetVar(const std::vector<uint8_t>& in, size_t& pos, uint32_t& v) {
    v = 0;
    uint32_t shift = 0;
    while (pos < in.size()) {
        uint8_t b = in[pos++];
        v |= (uint32_t)(b & 0x7F) << shift;
        if (!(b & 0x80)) return true;
        shift += 7;
        if (shift > 28) return false;
    }
    return false;
}

// ---------------------------------------------------------------- RLE
void PackGrid(const std::vector<uint32_t>& px, std::vector<uint8_t>& out) {
    size_t i = 0, n = px.size();
    while (i < n) {
        uint32_t v = px[i];
        size_t j = i + 1;
        while (j < n && px[j] == v) ++j;
        PutVar(out, (uint32_t)(j - i));
        PutVar(out, v);
        i = j;
    }
}

bool UnpackGrid(const std::vector<uint8_t>& in, size_t& pos, std::vector<uint32_t>& px,
                size_t cells) {
    px.assign(cells, 0);
    size_t i = 0;
    while (i < cells) {
        uint32_t run = 0, val = 0;
        if (!GetVar(in, pos, run) || !GetVar(in, pos, val)) return false;
        if (run == 0) return false;
        if (i + run > cells) run = (uint32_t)(cells - i);
        for (uint32_t k = 0; k < run; ++k) px[i + k] = val;
        i += run;
    }
    return true;
}

// ---------------------------------------------------------------- 文件读写
bool ReadAllBytes(const std::wstring& path, std::vector<uint8_t>& out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) {
        fclose(f);
        return false;
    }
    out.resize((size_t)n);
    bool ok = fread(out.data(), (size_t)n, 1, f) == 1;
    fclose(f);
    return ok;
}

bool WriteSpace(const std::wstring& path, uint32_t dayKey, const Space& s) {
    if (s.empty()) return false;
    std::vector<uint8_t> buf;
    Header h = {};
    memcpy(h.magic, MAGIC, 4);
    h.version = FILE_VERSION;
    h.cellPx = (uint32_t)kCellPx;
    h.dayKey = dayKey;
    h.originX = s.originX;
    h.originY = s.originY;
    h.gridW = (uint32_t)s.w;
    h.gridH = (uint32_t)s.h;
    buf.reserve(kHeaderSize + (size_t)s.w * s.h / 2);   // 粗估（稀疏数据更小）
    buf.insert(buf.end(), (const uint8_t*)&h, (const uint8_t*)&h + sizeof(h));
    PackGrid(s.click, buf);
    PackGrid(s.move, buf);

    size_t slash = path.find_last_of(L'\\');
    if (slash != std::wstring::npos) EnsureDirectoryDeep(path.substr(0, slash));
    const std::wstring tmp = path + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) return false;
    bool ok = fwrite(buf.data(), buf.size(), 1, f) == 1;
    fclose(f);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

// 后台线程主体（定义在 ReadSpace 之后）
void LoaderLoop();

bool ReadSpace(const std::wstring& path, Space& s) {
    std::vector<uint8_t> buf;
    if (!ReadAllBytes(path, buf) || buf.size() < kHeaderSize) return false;
    Header h = {};
    memcpy(&h, buf.data(), sizeof(h));
    if (memcmp(h.magic, MAGIC, 4) != 0) return false;
    // version 1 = 4px 网格（当前写入格式）；version 2 = 2px 网格（试验版本，只读）
    if (h.version == FILE_VERSION) {
        if (h.cellPx != (uint32_t)kCellPx) return false;
    } else if (h.version == 2) {
        if (h.cellPx != 2) return false;
    } else {
        return false;
    }
    if (h.gridW == 0 || h.gridH == 0) return false;
    size_t cells = (size_t)h.gridW * h.gridH;
    if (cells > kMaxCells) return false;
    size_t pos = kHeaderSize;
    std::vector<uint32_t> rawClick, rawMove;
    if (!UnpackGrid(buf, pos, rawClick, cells)) return false;
    if (!UnpackGrid(buf, pos, rawMove, cells)) return false;

    s.originX = h.originX;
    s.originY = h.originY;
    if (h.cellPx == (uint32_t)kCellPx) {
        s.w = (int)h.gridW;
        s.h = (int)h.gridH;
        s.click = std::move(rawClick);
        s.move = std::move(rawMove);
        return true;
    }
    // 2px 网格：按 2×2 合并到 4px，总计数不变
    const int ox = FloorDiv(h.originX, kCellPx) * kCellPx;
    const int oy = FloorDiv(h.originY, kCellPx) * kCellPx;
    const int nw = FloorDiv(h.originX + (int)h.gridW * 2 - 1 - ox, kCellPx) + 1;
    const int nh = FloorDiv(h.originY + (int)h.gridH * 2 - 1 - oy, kCellPx) + 1;
    if (nw <= 0 || nh <= 0 || (size_t)nw * nh > kMaxCells) return false;
    s.originX = ox;
    s.originY = oy;
    s.w = nw;
    s.h = nh;
    s.click.assign((size_t)nw * nh, 0);
    s.move.assign((size_t)nw * nh, 0);
    auto downsample = [&](const std::vector<uint32_t>& src, std::vector<uint32_t>& dst) {
        for (int y = 0; y < (int)h.gridH; ++y) {
            const int ny = FloorDiv(h.originY + y * 2 - oy, kCellPx);
            for (int x = 0; x < (int)h.gridW; ++x) {
                const uint32_t c = src[(size_t)y * h.gridW + x];
                if (!c) continue;
                const int nx = FloorDiv(h.originX + x * 2 - ox, kCellPx);
                dst[(size_t)ny * nw + nx] += c;
            }
        }
    };
    downsample(rawClick, s.click);
    downsample(rawMove, s.move);
    return true;
}

// ---------------------------------------------------------------- 后台加载
void LoaderLoop() {
    for (;;) {
        uint32_t day = 0;
        {
            std::unique_lock<std::mutex> lk(g_loadMx);
            g_loadCv.wait(lk, [] { return g_loadStop || !g_loadQueue.empty(); });
            if (g_loadStop) return;
            day = g_loadQueue.front();
            g_loadQueue.pop_front();
        }
        Space sp;
        const bool ok = ReadSpace(DayPath(day), sp);
        {
            std::lock_guard<std::mutex> lk(g_loadMx);
            g_loadPending.erase(day);
            if (ok) g_loadReady[day] = std::move(sp);
            else g_loadFailed.insert(day);
        }
        if (ok) {
            if (HWND h = g_notifyHwnd.load()) PostMessageW(h, WM_APP_CURSOR_READY, 0, 0);
        }
    }
}

void RequestLoad(uint32_t dayKey) {
    std::lock_guard<std::mutex> lk(g_loadMx);
    if (g_loadFailed.count(dayKey) || g_loadPending.count(dayKey) || g_loadReady.count(dayKey))
        return;
    // 快速翻页时只保留最新请求，避免积压
    for (uint32_t k : g_loadQueue) g_loadPending.erase(k);
    g_loadQueue.clear();
    g_loadPending.insert(dayKey);
    g_loadQueue.push_back(dayKey);
    g_loadCv.notify_one();
}

bool TakeReady(uint32_t dayKey, Space& out) {
    std::lock_guard<std::mutex> lk(g_loadMx);
    auto it = g_loadReady.find(dayKey);
    if (it == g_loadReady.end()) return false;
    out = std::move(it->second);
    g_loadReady.erase(it);
    return true;
}

// ---------------------------------------------------------------- 累加
void AddPoint(Space& s, int sx, int sy, bool isMove) {
    if (s.empty()) return;
    int cx = FloorDiv(sx - s.originX, kCellPx);
    int cy = FloorDiv(sy - s.originY, kCellPx);
    if (cx < 0 || cy < 0 || cx >= s.w || cy >= s.h) {
        ExpandTo(s, cx, cy, cx, cy);
        cx = FloorDiv(sx - s.originX, kCellPx);
        cy = FloorDiv(sy - s.originY, kCellPx);
    }
    if (cx < 0 || cy < 0 || cx >= s.w || cy >= s.h) return;
    auto& v = isMove ? s.move : s.click;
    ++v[(size_t)cy * s.w + cx];
    ++g_stamp;
}

uint64_t SumOf(const Space& s, bool isMove) {
    const auto& v = isMove ? s.move : s.click;
    uint64_t sum = 0;
    for (uint32_t c : v) sum += c;
    return sum;
}

void MergeInto(Space& dst, const Space& src) {
    if (dst.empty() || src.empty()) return;
    int dx = FloorDiv(src.originX - dst.originX, kCellPx);
    int dy = FloorDiv(src.originY - dst.originY, kCellPx);
    ExpandTo(dst, dx, dy, dx + src.w - 1, dy + src.h - 1);
    dx = FloorDiv(src.originX - dst.originX, kCellPx);
    dy = FloorDiv(src.originY - dst.originY, kCellPx);
    for (int y = 0; y < src.h; ++y) {
        uint32_t* dc = &dst.click[(size_t)(y + dy) * dst.w + dx];
        uint32_t* dm = &dst.move[(size_t)(y + dy) * dst.w + dx];
        const uint32_t* sc = &src.click[(size_t)y * src.w];
        const uint32_t* sm = &src.move[(size_t)y * src.w];
        for (int x = 0; x < src.w; ++x) { dc[x] += sc[x]; dm[x] += sm[x]; }
    }
}

// 从所有日文件重建总计（今日用内存里的 g_today，其余读日文件）
void RebuildTotalFromDays() {
    const RECT uni = UnionOfMonitors();
    Space total = MakeInitialSpace();
    CoverRect(total, uni);
    MergeInto(total, g_today);

    const std::wstring root = CursorDir();
    WIN32_FIND_DATAW fd{};
    HANDLE hy = FindFirstFileW((root + L"\\*").c_str(), &fd);
    if (hy != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (fd.cFileName[0] == L'.') continue;
            std::wstring ydir = root + L"\\" + fd.cFileName;
            WIN32_FIND_DATAW fm{};
            HANDLE hm = FindFirstFileW((ydir + L"\\*").c_str(), &fm);
            if (hm == INVALID_HANDLE_VALUE) continue;
            do {
                if (!(fm.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                if (fm.cFileName[0] == L'.') continue;
                std::wstring mdir = ydir + L"\\" + fm.cFileName;
                WIN32_FIND_DATAW ff{};
                HANDLE hf = FindFirstFileW((mdir + L"\\*.dat").c_str(), &ff);
                if (hf == INVALID_HANDLE_VALUE) continue;
                do {
                    if (ff.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                    std::wstring name = ff.cFileName;
                    if (name.size() != 12) continue;
                    uint32_t day = (uint32_t)wcstoul(name.substr(0, 8).c_str(), nullptr, 10);
                    if (day == 0 || day == g_todayKey) continue;
                    Space sp;
                    if (ReadSpace(mdir + L"\\" + name, sp)) MergeInto(total, sp);
                } while (FindNextFileW(hf, &ff));
                FindClose(hf);
            } while (FindNextFileW(hm, &fm));
            FindClose(hm);
        } while (FindNextFileW(hy, &fd));
        FindClose(hy);
    }
    g_total = std::move(total);
    CoverRect(g_total, uni);
    LogLine(L"cursor store: total rebuilt clicks=%llu moves=%llu (today clicks=%llu moves=%llu)",
            (unsigned long long)SumOf(g_total, false), (unsigned long long)SumOf(g_total, true),
            (unsigned long long)SumOf(g_today, false), (unsigned long long)SumOf(g_today, true));
}

void FillView(const Space& s, GridView& out) {
    out = GridView{};
    if (s.empty()) return;
    out.click = s.click.data();
    out.move = s.move.data();
    out.w = s.w;
    out.h = s.h;
    out.cellPx = kCellPx;
    out.originX = s.originX;
    out.originY = s.originY;
    out.valid = true;
}

void Rollover(uint32_t next) {
    LogLine(L"cursor rollover %u -> %u", g_todayKey, next);
    WriteSpace(DayPath(g_todayKey), g_todayKey, g_today);
    g_today = MakeInitialSpace();
    g_todayKey = next;
    SaveAll();
}

} // namespace

// ---------------------------------------------------------------- 对外接口
// 读不出来的已有文件先留一份 .bak，避免后续保存把原始数据覆盖掉
void PreserveUnreadable(const std::wstring& path) {
    const DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) return;
    const std::wstring bak = path + L".bak";
    if (GetFileAttributesW(bak.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (CopyFileW(path.c_str(), bak.c_str(), TRUE))
            LogLine(L"cursor store: 保留无法读取的文件 %ls", bak.c_str());
    }
}

bool Init() {
    EnsureDirectoryDeep(CursorDir());
    const RECT uni = UnionOfMonitors();
    g_todayKey = DayKeyNow(g_cfg.dayStartHour);

    if (!ReadSpace(DayPath(g_todayKey), g_today)) {
        PreserveUnreadable(DayPath(g_todayKey));
        g_today = MakeInitialSpace();
    }
    CoverRect(g_today, uni);
    g_total = MakeInitialSpace();
    CoverRect(g_total, uni);

    RebuildTotalFromDays();
    g_cache.clear();
    {
        std::lock_guard<std::mutex> lk(g_loadMx);
        g_loadStop = false;
        g_loadQueue.clear();
        g_loadPending.clear();
        g_loadFailed.clear();
        g_loadReady.clear();
    }
    g_loadThread = std::thread(LoaderLoop);
    g_inited = true;
    g_lastSave = NowMs();
    LogLine(L"cursor store init: today=%u clicks=%llu moves=%llu grid=%dx%d cell=%d origin=(%d,%d)",
            g_todayKey, (unsigned long long)SumOf(g_today, false),
            (unsigned long long)SumOf(g_today, true), g_today.w, g_today.h, kCellPx,
            g_today.originX, g_today.originY);
    return true;
}

void Shutdown() {
    if (!g_inited) return;
    SaveAll();
    {
        std::lock_guard<std::mutex> lk(g_loadMx);
        g_loadStop = true;
    }
    g_loadCv.notify_all();
    if (g_loadThread.joinable()) g_loadThread.join();
    {
        std::lock_guard<std::mutex> lk(g_loadMx);
        g_loadReady.clear();
        g_loadPending.clear();
        g_loadQueue.clear();
    }
    g_inited = false;
    g_today = Space{};
    g_total = Space{};
    g_cache.clear();
}

void SaveAll() {
    if (!g_inited) return;
    if (!g_today.empty()) WriteSpace(DayPath(g_todayKey), g_todayKey, g_today);
    if (!g_total.empty()) WriteSpace(DayPath(0), 0, g_total);
    g_lastSave = NowMs();
}

void OnTimer() {
    if (!g_inited) return;
    uint32_t cur = DayKeyNow(g_cfg.dayStartHour);
    if (cur != g_todayKey) Rollover(cur);
    if (NowMs() - g_lastSave >= 15000) SaveAll();
}

uint32_t TodayKey() { return g_todayKey; }

uint64_t DataStamp() { return g_stamp; }

void AddClick(int screenX, int screenY) {
    if (!g_inited) return;
    AddPoint(g_today, screenX, screenY, false);
    AddPoint(g_total, screenX, screenY, false);
}

void AddMove(int screenX, int screenY) {
    if (!g_inited) return;
    AddPoint(g_today, screenX, screenY, true);
    AddPoint(g_total, screenX, screenY, true);
}

bool GetView(uint32_t dayKey, GridView& out) {
    out = GridView{};
    if (!g_inited) return false;
    if (dayKey == 0) {
        FillView(g_total, out);
        return out.valid;
    }
    if (dayKey == g_todayKey) {
        FillView(g_today, out);
        return out.valid;
    }
    auto it = g_cache.find(dayKey);
    if (it == g_cache.end()) {
        Space s;
        if (!TakeReady(dayKey, s)) {
            RequestLoad(dayKey);   // 后台读取，本次先返回无数据
            return false;
        }
        if (g_cache.size() >= kCacheLimit) g_cache.clear();
        it = g_cache.emplace(dayKey, std::move(s)).first;
    }
    FillView(it->second, out);
    return out.valid;
}

void SetNotifyWindow(HWND hwnd) { g_notifyHwnd.store(hwnd); }

void MaxOf(const GridView& v, uint32_t& maxClick, uint32_t& maxMove) {
    maxClick = 0;
    maxMove = 0;
    if (!v.valid) return;
    const size_t n = (size_t)v.w * v.h;
    for (size_t i = 0; i < n; ++i) {
        if (v.click[i] > maxClick) maxClick = v.click[i];
        if (v.move[i] > maxMove) maxMove = v.move[i];
    }
}

} // namespace cursorstore
