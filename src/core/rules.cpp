#include "core/rules.h"

#include "core/util.h"

namespace rules {
namespace {

std::vector<Rule> g_list;

// 前台进程缓存：同一个窗口不重复查进程路径
struct FocusCache {
    HWND       hwnd = nullptr;
    uint64_t   tick = 0;
    std::wstring path;
    bool       valid = false;
} g_focus;

constexpr uint64_t kFocusTtlMs = 500;

std::wstring RulesPath() { return GetExeDir() + L"\\rules.ini"; }

std::wstring Trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring Upper(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towupper(c);
    return s;
}

std::wstring ExpandPath(const std::wstring& path) {
    wchar_t buf[1024];
    DWORD n = ExpandEnvironmentStringsW(path.c_str(), buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n > 0 && n <= sizeof(buf) / sizeof(buf[0])) return std::wstring(buf, n - 1);
    return path;
}

std::vector<std::wstring> SplitKeys(const std::wstring& s) {
    std::vector<std::wstring> out;
    std::wstring cur;
    for (wchar_t c : s) {
        if (c == L'|' || c == L',' || c == L' ' || c == L';') {
            if (!cur.empty()) { out.push_back(Upper(cur)); cur.clear(); }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(Upper(cur));
    return out;
}

std::wstring JoinKeys(const std::vector<std::wstring>& keys) {
    std::wstring out;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (i) out += L'|';
        out += keys[i];
    }
    return out;
}

std::wstring ForegroundProcessPath() {
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return L"";
    const uint64_t now = NowMs();
    if (g_focus.hwnd == hwnd && g_focus.valid && now - g_focus.tick < kFocusTtlMs) {
        return g_focus.path;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    std::wstring path;
    if (pid) {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (h) {
            wchar_t buf[1024];
            DWORD n = (DWORD)(sizeof(buf) / sizeof(buf[0]));
            if (QueryFullProcessImageNameW(h, 0, buf, &n)) path.assign(buf, n);
            CloseHandle(h);
        }
    }
    g_focus.hwnd = hwnd;
    g_focus.tick = now;
    g_focus.path = path;
    g_focus.valid = true;
    return path;
}

bool PathMatches(const Rule& r, const std::wstring& exePath) {
    if (exePath.empty()) return false;
    std::wstring want = ExpandPath(r.path);
    if (want.empty()) return false;
    if (Upper(want) == Upper(exePath)) return true;
    // 规则里只写了文件名（不含目录）时按文件名匹配
    if (want.find(L'\\') == std::wstring::npos && want.find(L'/') == std::wstring::npos) {
        size_t pos = exePath.find_last_of(L"\\/");
        std::wstring name = (pos == std::wstring::npos) ? exePath : exePath.substr(pos + 1);
        return Upper(want) == Upper(name);
    }
    return false;
}

} // namespace

std::wstring KeyName(unsigned vk) {
    if (vk >= 'A' && vk <= 'Z') return std::wstring(1, (wchar_t)vk);
    if (vk >= '0' && vk <= '9') return std::wstring(1, (wchar_t)vk);
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    switch (vk) {
        case VK_SPACE: return L"SPACE";
        case VK_RETURN: return L"ENTER";
        case VK_TAB: return L"TAB";
        case VK_ESCAPE: return L"ESC";
        case VK_SHIFT: return L"SHIFT";
        case VK_CONTROL: return L"CTRL";
        case VK_MENU: return L"ALT";
        case VK_LEFT: return L"LEFT";
        case VK_RIGHT: return L"RIGHT";
        case VK_UP: return L"UP";
        case VK_DOWN: return L"DOWN";
        default: break;
    }
    return L"";
}

void Load() {
    g_list.clear();
    const std::wstring file = RulesPath();
    int count = IniGetInt(file, L"list", L"count", -1);
    if (count < 0) {
        // 首次运行：写入默认名单（osu! 把 Z/X/C 当作点击）
        Rule r;
        r.note = L"osu!lazer";
        r.path = L"C:\\Users\\%UserName%\\AppData\\Local\\osulazer\\current\\osu!.exe";
        r.move = true;
        r.click = true;
        r.keys = true;
        r.clickKeys = {L"Z", L"X", L"C"};
        g_list.push_back(r);
        Save();
        LogLine(L"rules: 首次运行，写入默认名单");
        return;
    }
    count = std::clamp(count, 0, 64);
    for (int i = 0; i < count; ++i) {
        const std::wstring sec = std::to_wstring(i);
        Rule r;
        r.note = IniGetStr(file, sec.c_str(), L"note", L"");
        r.path = IniGetStr(file, sec.c_str(), L"path", L"");
        if (r.path.empty()) continue;
        r.move = IniGetInt(file, sec.c_str(), L"move", 1) != 0;
        r.click = IniGetInt(file, sec.c_str(), L"click", 1) != 0;
        r.keys = IniGetInt(file, sec.c_str(), L"keys", 1) != 0;
        r.clickKeys = SplitKeys(IniGetStr(file, sec.c_str(), L"click_keys", L""));
        g_list.push_back(r);
    }
    LogLine(L"rules: 载入 %zu 条", g_list.size());

}

void Save() {
    const std::wstring file = RulesPath();
    // 先清空旧文件，避免删掉规则后残留
    DeleteFileW(file.c_str());
    // 先写 UTF-16 BOM，让后续写入保持 Unicode（备注可能是中文）
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        const WORD bom = 0xFEFF;
        DWORD written = 0;
        WriteFile(h, &bom, sizeof(bom), &written, nullptr);
        CloseHandle(h);
    }
    IniSetInt(file, L"list", L"count", (int)g_list.size());
    for (size_t i = 0; i < g_list.size(); ++i) {
        const std::wstring sec = std::to_wstring(i);
        IniSetStr(file, sec.c_str(), L"note", g_list[i].note);
        IniSetStr(file, sec.c_str(), L"path", g_list[i].path);
        IniSetInt(file, sec.c_str(), L"move", g_list[i].move ? 1 : 0);
        IniSetInt(file, sec.c_str(), L"click", g_list[i].click ? 1 : 0);
        IniSetInt(file, sec.c_str(), L"keys", g_list[i].keys ? 1 : 0);
        IniSetStr(file, sec.c_str(), L"click_keys", JoinKeys(g_list[i].clickKeys));
    }
}

std::vector<Rule>& List() { return g_list; }

const Rule* Active() {
    std::wstring path = ForegroundProcessPath();
    if (path.empty()) return nullptr;
    for (const auto& r : g_list) {
        if (PathMatches(r, path)) return &r;
    }
    return nullptr;
}

bool RecordMove() {
    const Rule* r = Active();
    return r ? r->move : true;
}
bool RecordClick() {
    const Rule* r = Active();
    return r ? r->click : true;
}
bool RecordKey() {
    const Rule* r = Active();
    return r ? r->keys : true;
}
bool KeyIsClick(unsigned vk) {
    const Rule* r = Active();
    if (!r || r->clickKeys.empty()) return false;
    const std::wstring name = KeyName(vk);
    if (name.empty()) return false;
    for (const auto& k : r->clickKeys) {
        if (Upper(k) == name) return true;
    }
    return false;
}

} // namespace rules
