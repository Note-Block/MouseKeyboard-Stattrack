#include "core/util.h"

#include <string>
#include <sys/stat.h>

static std::wstring g_exePath;

std::wstring GetExePath() {
    if (!g_exePath.empty()) return g_exePath;
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    g_exePath.assign(buf, n);
    return g_exePath;
}

std::wstring GetExeDir() {
    std::wstring p = GetExePath();
    size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L".";
    return p.substr(0, pos);
}

std::wstring GetDataDir() { return GetExeDir() + L"\\data"; }

std::wstring GetSettingsPath() { return GetExeDir() + L"\\settings.ini"; }

void EnsureDirectory(const std::wstring& dir) { CreateDirectoryW(dir.c_str(), nullptr); }

// 逐级创建目录（CreateDirectory 只建一级，这里按分隔符逐段建）
void EnsureDirectoryDeep(const std::wstring& dir) {
    std::wstring cur;
    cur.reserve(dir.size());
    for (size_t i = 0; i < dir.size(); ++i) {
        wchar_t ch = dir[i];
        cur.push_back(ch);
        if ((ch == L'\\' || ch == L'/') && cur.size() > 3) {
            if (cur[cur.size() - 2] != L':')
                CreateDirectoryW(cur.substr(0, cur.size() - 1).c_str(), nullptr);
        }
    }
    if (!cur.empty()) CreateDirectoryW(cur.c_str(), nullptr);
}

static void LogCreateParent() {
    EnsureDirectory(GetDataDir());
}

void LogLine(const wchar_t* fmt, ...) {
    static bool once = false;
    if (!once) { LogCreateParent(); once = true; }
    wchar_t buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    SYSTEMTIME st;
    GetLocalTime(&st);
    FILE* f = nullptr;
    std::wstring path = GetDataDir() + L"\\log.txt";
    if (_wfopen_s(&f, path.c_str(), L"a, ccs=UTF-8") == 0 && f) {
        fwprintf(f, L"[%04d-%02d-%02d %02d:%02d:%02d] %ls\n", st.wYear, st.wMonth, st.wDay,
                 st.wHour, st.wMinute, st.wSecond, buf);
        fclose(f);
    }
}

// ---------------- 日期 ----------------

// 返回“本地时间 - hours 小时”的 UTC FILETIME
static FILETIME LocalNowMinusHours(int hours) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    FILETIME ft;
    SystemTimeToFileTime(&st, &ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    u.QuadPart -= (uint64_t)hours * 3600ULL * 10000000ULL;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    return ft;
}

uint32_t DayKeyNow(int startHour) {
    if (startHour < 0) startHour = 0;
    if (startHour > 23) startHour = 23;
    // LocalNowMinusHours 已经按“本地墙上时间”做了减法，
    // 这里不能再做一次 UTC→本地 转换（否则会多出 8 小时，晚上 21 点后就跨到第二天）
    FILETIME ft = LocalNowMinusHours(startHour);
    SYSTEMTIME st;
    FileTimeToSystemTime(&ft, &st);
    return MakeDayKey(st.wYear, st.wMonth, st.wDay);
}

uint32_t MakeDayKey(int y, int m, int d) { return (uint32_t)(y * 10000 + m * 100 + d); }

void SplitDayKey(uint32_t key, int& y, int& m, int& d) {
    y = (int)(key / 10000);
    m = (int)((key / 100) % 100);
    d = (int)(key % 100);
}

uint32_t DayKeyAddDays(uint32_t key, int delta) {
    int y, m, d;
    SplitDayKey(key, y, m, d);
    SYSTEMTIME st = {};
    st.wYear = (WORD)y;
    st.wMonth = (WORD)m;
    st.wDay = (WORD)d;
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) return key;
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    u.QuadPart += (int64_t)delta * 864000000000LL;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    SYSTEMTIME out;
    if (!FileTimeToSystemTime(&ft, &out)) return key;
    return MakeDayKey(out.wYear, out.wMonth, out.wDay);
}

int DaysInMonth(int y, int m) {
    static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 30;
    if (m == 2) {
        bool leap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
        return leap ? 29 : 28;
    }
    return d[m - 1];
}

int WeekdayMon(int y, int m, int d) {
    SYSTEMTIME st = {};
    st.wYear = (WORD)y;
    st.wMonth = (WORD)m;
    st.wDay = (WORD)d;
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) return 0;
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    uint64_t days = u.QuadPart / 864000000000ULL; // 1601-01-01 为周一
    return (int)(days % 7);
}

int DayKeyDiff(uint32_t a, uint32_t b) {
    int ay, am, ad, by, bm, bd;
    SplitDayKey(a, ay, am, ad);
    SplitDayKey(b, by, bm, bd);
    SYSTEMTIME sa = {}, sb = {};
    sa.wYear = (WORD)ay; sa.wMonth = (WORD)am; sa.wDay = (WORD)ad;
    sb.wYear = (WORD)by; sb.wMonth = (WORD)bm; sb.wDay = (WORD)bd;
    FILETIME fa, fb;
    SystemTimeToFileTime(&sa, &fa);
    SystemTimeToFileTime(&sb, &fb);
    ULARGE_INTEGER ua, ub;
    ua.LowPart = fa.dwLowDateTime; ua.HighPart = fa.dwHighDateTime;
    ub.LowPart = fb.dwLowDateTime; ub.HighPart = fb.dwHighDateTime;
    return (int)((int64_t)(ua.QuadPart - ub.QuadPart) / 864000000000LL);
}

int MonthOfYearKey(uint32_t dayKey) { return (int)((dayKey / 100) % 100); }

std::wstring FmtDate(uint32_t key) {
    int y, m, d;
    SplitDayKey(key, y, m, d);
    wchar_t buf[32];
    swprintf_s(buf, L"%04d-%02d-%02d", y, m, d);
    return buf;
}

std::wstring FmtDateCn(uint32_t key) {
    int y, m, d;
    SplitDayKey(key, y, m, d);
    wchar_t buf[48];
    swprintf_s(buf, L"%d年%d月%d日", y, m, d);
    return buf;
}

std::wstring FmtWeekdayCn(int dowMon) {
    static const wchar_t* names[] = {L"周一", L"周二", L"周三", L"周四", L"周五", L"周六", L"周日"};
    if (dowMon < 0 || dowMon > 6) return L"";
    return names[dowMon];
}

// ---------------- 数字 ----------------

std::wstring FmtU64(uint64_t v) {
    wchar_t raw[32];
    swprintf_s(raw, L"%llu", (unsigned long long)v);
    std::wstring s(raw);
    std::wstring out;
    int cnt = 0;
    for (int i = (int)s.size() - 1; i >= 0; --i) {
        out.push_back(s[i]);
        if (++cnt % 3 == 0 && i > 0) out.push_back(L',');
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::wstring FmtPlainU64(uint64_t v) {
    wchar_t raw[32];
    swprintf_s(raw, L"%llu", (unsigned long long)v);
    return raw;
}

std::wstring FmtDouble(double v, int decimals) {
    if (!std::isfinite(v)) v = 0.0;
    wchar_t fmt[8];
    swprintf_s(fmt, L"%%.%df", decimals < 0 ? 0 : (decimals > 6 ? 6 : decimals));
    wchar_t raw[64];
    swprintf_s(raw, fmt, v);
    std::wstring s(raw);
    size_t dot = s.find(L'.');
    std::wstring intPart = (dot == std::wstring::npos) ? s : s.substr(0, dot);
    std::wstring rest = (dot == std::wstring::npos) ? L"" : s.substr(dot);
    bool neg = !intPart.empty() && intPart[0] == L'-';
    if (neg) intPart.erase(intPart.begin());
    std::wstring out;
    int cnt = 0;
    for (int i = (int)intPart.size() - 1; i >= 0; --i) {
        out.push_back(intPart[i]);
        if (++cnt % 3 == 0 && i > 0) out.push_back(L',');
    }
    std::reverse(out.begin(), out.end());
    if (neg) out.insert(out.begin(), L'-');
    return out + rest;
}

std::wstring FmtDist(double meters, int decimals) { return FmtDouble(meters, decimals); }

// ---------------- INI ----------------

int IniGetInt(const std::wstring& file, const wchar_t* sec, const wchar_t* key, int def) {
    wchar_t buf[64] = {};
    GetPrivateProfileStringW(sec, key, L"", buf, 64, file.c_str());
    if (!buf[0]) return def;
    wchar_t* end = nullptr;
    long v = wcstol(buf, &end, 10);
    if (end == buf) return def;
    return (int)v;
}

void IniSetInt(const std::wstring& file, const wchar_t* sec, const wchar_t* key, int val) {
    wchar_t buf[64];
    swprintf_s(buf, L"%d", val);
    WritePrivateProfileStringW(sec, key, buf, file.c_str());
}

std::wstring IniGetStr(const std::wstring& file, const wchar_t* sec, const wchar_t* key,
                       const wchar_t* def) {
    wchar_t buf[512] = {};
    GetPrivateProfileStringW(sec, key, L"", buf, 512, file.c_str());
    if (!buf[0]) return def ? def : L"";
    return buf;
}

void IniSetStr(const std::wstring& file, const wchar_t* sec, const wchar_t* key,
               const std::wstring& val) {
    WritePrivateProfileStringW(sec, key, val.c_str(), file.c_str());
}

bool FileExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES;
}

uint64_t NowMs() { return GetTickCount64(); }

std::wstring ExeDirOfModule() { return GetExeDir(); }

int DpiOf(HWND hwnd) {
    if (hwnd) {
        UINT d = GetDpiForWindow(hwnd);
        if (d) return (int)d;
    }
    HDC dc = GetDC(nullptr);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return dpi > 0 ? dpi : 96;
}

void RunHidden(const std::wstring& cmd, DWORD* exitCode, int timeoutMs) {
    if (exitCode) *exitCode = (DWORD)-1;
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    std::wstring mutableCmd = cmd;
    std::vector<wchar_t> buf(mutableCmd.begin(), mutableCmd.end());
    buf.push_back(L'\0');
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        nullptr, &si, &pi)) {
        return;
    }
    WaitForSingleObject(pi.hProcess, (DWORD)timeoutMs);
    DWORD code = 0;
    if (GetExitCodeProcess(pi.hProcess, &code) && exitCode) *exitCode = code;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}


// ---------- 显示器可见性校验 ----------
namespace {
struct RectHitCtx {
    const RECT* rc;
    int minW;
    int minH;
    bool ok;
};

BOOL CALLBACK RectHitProc(HMONITOR, HDC, LPRECT mon, LPARAM lp) {
    auto* ctx = reinterpret_cast<RectHitCtx*>(lp);
    RECT r{};
    if (!IntersectRect(&r, ctx->rc, mon)) return TRUE;
    if ((r.right - r.left) >= ctx->minW && (r.bottom - r.top) >= ctx->minH) {
        ctx->ok = true;
        return FALSE;
    }
    return TRUE;
}
} // namespace

bool IsRectMostlyOnScreen(const RECT& rc, int minW, int minH) {
    RectHitCtx ctx{&rc, minW, minH, false};
    EnumDisplayMonitors(nullptr, nullptr, RectHitProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.ok;
}

SIZE OuterSizeForClient(int w, int h, DWORD style, int dpi) {
    RECT rc = {0, 0, w, h};
    AdjustWindowRectExForDpi(&rc, style, FALSE, 0, dpi);
    SIZE sz;
    sz.cx = rc.right - rc.left;
    sz.cy = rc.bottom - rc.top;
    return sz;
}
