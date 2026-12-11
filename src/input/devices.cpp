#include "input/devices.h"

#include "core/config.h"
#include "store/store.h"
#include "core/util.h"

#include <hidsdi.h>
#pragma comment(lib, "hid.lib")

#include <cwctype>
#include <mutex>
#include <unordered_map>

namespace devices {
namespace {

struct Slot {
    Entry    entry;
    HANDLE   handle = nullptr;   // 在线时的设备句柄
    POINT    lastAbs = {INT_MIN, INT_MIN};
    uint64_t lastTick = 0;
};

std::mutex                     g_mtx;
std::vector<Slot>              g_slots;
std::unordered_map<HANDLE, size_t> g_byHandle;
std::vector<Entry>             g_all;      // 全部 Raw Input 设备
std::atomic<uint64_t>          g_lastRawTick{0};
std::atomic<uint64_t>          g_lastTabletTick{0};   // 最近一次「已标记为数位板」的设备活动
std::atomic<bool>              g_rawMatched{false};
HWND                           g_notify = nullptr;
std::unordered_map<std::wstring, std::wstring> g_nameCache; // 设备名缓存，避免反复 CreateFile
std::wstring                   g_lastActiveName;
std::mutex                     g_nameMtx;
int                            g_mapW = 2560, g_mapH = 1440;

// ---------------------------------------------------------------- 工具
std::wstring GetDevicePath(HANDLE h) {
    UINT sz = 0;
    if (GetRawInputDeviceInfoW(h, RIDI_DEVICENAME, nullptr, &sz) != 0 || sz == 0) return L"";
    std::vector<wchar_t> buf(sz + 2, 0);
    if (GetRawInputDeviceInfoW(h, RIDI_DEVICENAME, buf.data(), &sz) == (UINT)-1) return L"";
    return buf.data();
}

std::vector<std::wstring> SplitPath(const std::wstring& path) {
    std::vector<std::wstring> parts;
    std::wstring cur;
    for (wchar_t c : path) {
        if (c == L'#') {
            parts.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    parts.push_back(cur);
    return parts;
}

std::wstring Upper(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towupper(c);
    return s;
}

// 稳定键：优先 VID_xxxx&PID_xxxx，否则用路径第 2 段
std::wstring MakeKey(const std::wstring& path) {
    auto parts = SplitPath(path);
    std::wstring seg = parts.size() > 1 ? Upper(parts[1]) : Upper(path);
    std::wstring vid;
    size_t vp = seg.find(L"VID_");
    size_t pp = seg.find(L"PID_");
    if (vp != std::wstring::npos && pp != std::wstring::npos) {
        vid = seg.substr(vp, pp - vp + 8); // VID_xxxx&PID_xxxx
        return vid;
    }
    return seg;
}

std::wstring VidOf(const std::wstring& key) {
    if (key.size() > 16 && key.compare(0, 4, L"VID_") == 0) return key;
    return L"";
}

std::wstring FriendlyName(const std::wstring& path) {
    // 1) 先试 HID 产品字符串
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        f = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                        0, nullptr);
    }
    if (f != INVALID_HANDLE_VALUE) {
        wchar_t buf[256] = {};
        bool ok = HidD_GetProductString(f, buf, sizeof(buf)) != FALSE;
        CloseHandle(f);
        if (ok && buf[0]) return buf;
    }
    // 2) 退回路径里可读的一段
    auto parts = SplitPath(path);
    if (parts.size() > 1 && !parts[1].empty()) return parts[1];
    return path.empty() ? L"未知设备" : path;
}

struct DevInfo {
    UINT type = 0;
    USHORT page = 0;
    USHORT usage = 0;
    bool valid = false;
};

DevInfo GetInfo(HANDLE h) {
    DevInfo d;
    RID_DEVICE_INFO info = {};
    info.cbSize = sizeof(info);
    UINT sz = sizeof(info);
    if (GetRawInputDeviceInfoW(h, RIDI_DEVICEINFO, &info, &sz) == (UINT)-1) return d;
    d.valid = true;
    d.type = info.dwType;
    if (info.dwType == RIM_TYPEHID) {
        d.page = info.hid.usUsagePage;
        d.usage = info.hid.usUsage;
    }
    return d;
}

bool IsPointerDevice(const DevInfo& d) {
    if (d.type == RIM_TYPEMOUSE) return true;
    if (d.type != RIM_TYPEHID) return false;
    if (d.page == 0x01 && (d.usage == 0x01 || d.usage == 0x02)) return true; // 指针 / 鼠标
    if (d.page == 0x0D && d.usage >= 0x01 && d.usage <= 0x05) return true;   // 数字化仪/笔/触摸
    return false;
}

Kind Classify(const DevInfo& d, const std::wstring& path) {
    if (d.type == RIM_TYPEHID && d.page == 0x0D) {
        if (d.usage == 0x01 || d.usage == 0x02 || d.usage == 0x03) return Kind::Digitizer;
        return Kind::Unknown; // 触摸屏 / 触摸板
    }
    if (d.type == RIM_TYPEMOUSE) {
        std::wstring low = Upper(path);
        if (low.find(L"WACOM") != std::wstring::npos || low.find(L"DIGITIZER") != std::wstring::npos ||
            low.find(L"STYLUS") != std::wstring::npos || low.find(L"056A") != std::wstring::npos) {
            return Kind::Digitizer;
        }
        return Kind::Mouse;
    }
    if (d.type == RIM_TYPEHID && d.page == 0x01 && d.usage == 0x02) return Kind::Mouse;
    return Kind::Unknown;
}

Slot* FindSlotLocked(const std::wstring& key) {
    for (auto& s : g_slots)
        if (s.entry.key == key) return &s;
    return nullptr;
}

Slot& EnsureSlotLocked(const std::wstring& key) {
    if (Slot* s = FindSlotLocked(key)) return *s;
    g_slots.push_back(Slot{});
    Slot& s = g_slots.back();
    s.entry.key = key;
    s.entry.name = key;
    s.entry.vid = VidOf(key);
    return s;
}

double Dpi() {
    int dpi = g_cfg.dpi;
    if (dpi < 10) dpi = 800;
    return (double)dpi;
}

void AddDistance(double meters) {
    if (!(meters > 0.0) || !std::isfinite(meters)) return;
    store::LiveToday().moveM.fetch_add(meters, std::memory_order_relaxed);
    store::LiveTotal().moveM.fetch_add(meters, std::memory_order_relaxed);
}

// ---------------- 设置持久化 ----------------
std::vector<std::wstring> ReadList(const wchar_t* key) {
    std::vector<std::wstring> out;
    std::wstring raw = IniGetStr(GetSettingsPath(), L"devices", key, L"");
    size_t start = 0;
    while (start <= raw.size()) {
        size_t end = raw.find(L';', start);
        if (end == std::wstring::npos) end = raw.size();
        std::wstring item = raw.substr(start, end - start);
        if (!item.empty() && item != L"-") out.push_back(item);
        if (end == raw.size()) break;
        start = end + 1;
    }
    return out;
}

void WriteList(const wchar_t* key, const std::vector<std::wstring>& list) {
    std::wstring raw;
    for (size_t i = 0; i < list.size(); ++i) {
        if (i) raw += L';';
        raw += list[i];
    }
    if (raw.empty()) raw = L"-";
    IniSetStr(GetSettingsPath(), L"devices", key, raw);
}

} // namespace

// ---------------------------------------------------------------- 生命周期
void Init() {
    auto tablets = ReadList(L"tablet");
    auto excluded = ReadList(L"excluded");
    auto manual = ReadList(L"manual");
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_slots.clear();
        auto mark = [&](const std::vector<std::wstring>& keys, int which) {
            for (const auto& k : keys) {
                Slot& s = EnsureSlotLocked(k);
                if (which == 0) s.entry.isTablet = true;
                if (which == 1) s.entry.excluded = true;
                if (which == 2) s.entry.manual = true;
            }
        };
        mark(tablets, 0);
        mark(excluded, 1);
        mark(manual, 2);
    }
    Refresh();
    LogLine(L"devices: %d slots", (int)Snapshot().size());
}

// 设备名缓存：第一次枚举时打开设备取产品名，之后一直复用，
// 避免每次热插拔刷新都去 CreateFile（某些驱动上这会阻塞几百毫秒，卡住输入线程）
const std::wstring& NameFor(const std::wstring& key, const std::wstring& path) {
    auto it = g_nameCache.find(key);
    if (it != g_nameCache.end()) return it->second;
    std::wstring n = FriendlyName(path);
    if (n.empty()) n = key;
    return g_nameCache.emplace(key, n).first->second;
}

void SetNotifyWindow(HWND h) { g_notify = h; }

void RequestRefresh() {
    if (g_notify) PostMessageW(g_notify, WM_APP_DEV_CHANGE, 0, 0);
}

void Refresh() {
    uint64_t t0 = NowMs();
    struct Found {
        std::wstring key, name, vid;
        Kind         kind;
        HANDLE       h;
    };
    std::vector<Found> found;
    std::vector<Entry> all;

    UINT n = 0;
    if (GetRawInputDeviceList(nullptr, &n, sizeof(RAWINPUTDEVICELIST)) == 0 && n > 0) {
        std::vector<RAWINPUTDEVICELIST> list(n);
        UINT got = GetRawInputDeviceList(list.data(), &n, sizeof(RAWINPUTDEVICELIST));
        if (got != (UINT)-1) {
            for (UINT i = 0; i < got; ++i) {
                HANDLE h = list[i].hDevice;
                std::wstring path = GetDevicePath(h);
                DevInfo di = GetInfo(h);
                std::wstring key = MakeKey(path);
                std::wstring name = NameFor(key, path); // 走缓存，只有新设备才会 CreateFile
                Kind kind = Classify(di, path);
                bool pointer = IsPointerDevice(di);

                Entry e;
                e.key = key;
                e.name = name;
                e.vid = VidOf(key);
                e.kind = kind;
                e.online = true;
                all.push_back(e);

                if (pointer) {
                    found.push_back(Found{key, name, VidOf(key), kind, h});
                }
            }
        }
    }

    std::lock_guard<std::mutex> lk(g_mtx);
    for (auto& s : g_slots) {
        s.entry.online = false;
        s.handle = nullptr;
        s.entry.lastTick = 0;
        s.entry.kind = Kind::Unknown;   // 重新分类，避免旧的 Mouse 标记残留
    }
    g_byHandle.clear();
    for (auto& f : found) {
        Slot& s = EnsureSlotLocked(f.key);
        s.entry.online = true;
        s.entry.vid = f.vid;
        if (!f.name.empty() && (s.entry.name.empty() || s.entry.name == s.entry.key))
            s.entry.name = f.name;
        // 同一物理设备只要有一个集合是数字化仪，就整体算笔
        if (f.kind == Kind::Digitizer) s.entry.kind = Kind::Digitizer;
        else if (s.entry.kind != Kind::Digitizer && f.kind == Kind::Mouse) s.entry.kind = Kind::Mouse;
        s.handle = f.h;
        g_byHandle[f.h] = (size_t)(&s - g_slots.data());
    }
    g_all = all;
    uint64_t ms = NowMs() - t0;
    if (ms > 150) LogLine(L"device refresh took %llu ms (%d devices)", (unsigned long long)ms, (int)all.size());
}

void Save() {
    std::vector<std::wstring> tablets, excluded, manual;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        for (const auto& s : g_slots) {
            if (s.entry.isTablet) tablets.push_back(s.entry.key);
            if (s.entry.excluded) excluded.push_back(s.entry.key);
            if (s.entry.manual) manual.push_back(s.entry.key);
        }
    }
    WriteList(L"tablet", tablets);
    WriteList(L"excluded", excluded);
    WriteList(L"manual", manual);
}

std::vector<Entry> Snapshot() {
    std::lock_guard<std::mutex> lk(g_mtx);
    std::vector<Entry> out;
    out.reserve(g_slots.size());
    for (const auto& s : g_slots) out.push_back(s.entry);
    // 未手动加入、也从没出现过移动的“全部设备”条目不必混进来
    return out;
}

std::vector<Entry> SnapshotAll() {
    std::lock_guard<std::mutex> lk(g_mtx);
    std::vector<Entry> out = g_all;
    // 补上已保存但当前离线的条目
    for (const auto& s : g_slots) {
        bool exists = false;
        for (const auto& e : out)
            if (e.key == s.entry.key) { exists = true; break; }
        if (!exists && s.entry.manual) {
            Entry e = s.entry;
            e.online = false;
            out.push_back(e);
        }
    }
    return out;
}

void SetTablet(const std::wstring& key, bool on) {
    std::lock_guard<std::mutex> lk(g_mtx);
    Slot& s = EnsureSlotLocked(key);
    s.entry.isTablet = on;
    if (on) s.entry.excluded = false;
}

void SetExcluded(const std::wstring& key, bool on) {
    std::lock_guard<std::mutex> lk(g_mtx);
    Slot& s = EnsureSlotLocked(key);
    s.entry.excluded = on;
}

void SetManual(const std::wstring& key, bool on) {
    std::lock_guard<std::mutex> lk(g_mtx);
    Slot& s = EnsureSlotLocked(key);
    s.entry.manual = on;
}

int CountTablet() {
    std::lock_guard<std::mutex> lk(g_mtx);
    int c = 0;
    for (const auto& s : g_slots)
        if (s.entry.isTablet) ++c;
    return c;
}

int CountMouse() {
    std::lock_guard<std::mutex> lk(g_mtx);
    int c = 0;
    for (const auto& s : g_slots)
        if (!s.entry.isTablet && !s.entry.excluded) ++c;
    return c;
}

// ---------------------------------------------------------------- 输入
void HandleRawMouse(HANDLE hDevice, USHORT usFlags, LONG dx, LONG dy) {
    uint64_t now = NowMs();

    std::lock_guard<std::mutex> lk(g_mtx);
    auto it = g_byHandle.find(hDevice);
    if (it == g_byHandle.end()) return;   // 注入事件 / 未知设备：不统计
    g_lastRawTick.store(now, std::memory_order_relaxed);
    g_rawMatched.store(true, std::memory_order_relaxed);
    Slot& s = g_slots[it->second];
    if (s.entry.isTablet) g_lastTabletTick.store(now, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk2(g_nameMtx);
        if (g_lastActiveName != s.entry.name) g_lastActiveName = s.entry.name;
    }
    s.lastTick = now;
    s.entry.lastTick = now;
    if (s.entry.excluded) return;

    bool forcedMouse = g_cfg.deviceMode == 1;
    bool forcedTablet = g_cfg.deviceMode == 2;
    bool tablet = forcedTablet || (!forcedMouse && s.entry.isTablet);
    bool absolute = (usFlags & MOUSE_MOVE_ABSOLUTE) != 0;
    double meters = 0.0;

    if (absolute && !forcedTablet) {
        // 绝对坐标：先归一化到像素，再按分类换算
        POINT cur = {dx, dy};
        if (s.lastAbs.x == INT_MIN) {
            s.lastAbs = cur;
            return;
        }
        double mw = g_mapW > 0 ? g_mapW : 1;
        double mh = g_mapH > 0 ? g_mapH : 1;
        double dxPix = (cur.x - s.lastAbs.x) / 65535.0 * mw;
        double dyPix = (cur.y - s.lastAbs.y) / 65535.0 * mh;
        s.lastAbs = cur;
        if (s.entry.isTablet) {
            double mmx = g_cfg.tabletWmm / mw;
            double mmy = g_cfg.tabletHmm / mh;
            meters = std::hypot(dxPix * mmx, dyPix * mmy) / 1000.0;
        } else {
            meters = std::hypot(dxPix, dyPix) / Dpi() * 0.0254;
        }
    } else if (absolute && forcedTablet) {
        POINT cur = {dx, dy};
        if (s.lastAbs.x == INT_MIN) {
            s.lastAbs = cur;
            return;
        }
        double dxNorm = (cur.x - s.lastAbs.x) / 65535.0;
        double dyNorm = (cur.y - s.lastAbs.y) / 65535.0;
        s.lastAbs = cur;
        meters = std::hypot(dxNorm * g_cfg.tabletWmm, dyNorm * g_cfg.tabletHmm) / 1000.0;
    } else {
        meters = std::hypot((double)dx, (double)dy) / Dpi() * 0.0254;
        s.lastAbs = {INT_MIN, INT_MIN};
    }


    if (meters > 0.0 && meters < 50.0) AddDistance(meters);
}

void HandleRawHid(HANDLE hDevice) {
    // 注意：HID 报告不能刷新 g_lastRawTick（那是「已经由 raw 统计过移动」的标志），
    // 否则触摸板/数位板的周期上报会让钩子永久不敢计数。
    uint64_t now = NowMs();
    std::lock_guard<std::mutex> lk(g_mtx);
    auto it = g_byHandle.find(hDevice);
    if (it == g_byHandle.end()) return;
    Slot& s = g_slots[it->second];
    if (s.entry.isTablet) g_lastTabletTick.store(now, std::memory_order_relaxed);
    s.lastTick = now;
    s.entry.lastTick = now;
}

uint64_t LastRawTick() { return g_lastRawTick.load(std::memory_order_relaxed); }

bool RawMatchedEver() { return g_rawMatched.load(std::memory_order_relaxed); }

std::wstring LastActiveName() {
    std::lock_guard<std::mutex> lk(g_nameMtx);
    return g_lastActiveName;
}

bool AnyTabletActive(uint64_t withinMs) {
    return NowMs() - g_lastTabletTick.load(std::memory_order_relaxed) <= withinMs;
}

void SetMapSize(int w, int h) {
    std::lock_guard<std::mutex> lk(g_mtx);
    g_mapW = w > 0 ? w : 1;
    g_mapH = h > 0 ? h : 1;
}

} // namespace devices
