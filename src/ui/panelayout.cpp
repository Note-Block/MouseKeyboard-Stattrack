#include "ui/panelayout.h"

#include "core/util.h"
#include "ui/layout.h"

#include <algorithm>
#include <cmath>

namespace panelayout {
namespace {

// 与主窗口默认外观一致的 100% 逻辑尺寸
constexpr double kKey = 64.0;
constexpr double kKeyGap = 8.0;
constexpr double kPanelH = 120.0;
constexpr double kGap = 12.0;
constexpr double kDateW = 232.0;

std::vector<Module> g_items;
std::vector<Preset> g_presets;

double BaseKeyboardW() { return kbl::Cols * kKey + (kbl::Cols - 1) * kKeyGap; }
double BaseKeyboardH() { return kbl::Rows * kKey + (kbl::Rows - 1) * kKeyGap; }
double BaseMouseH() { return kPanelH + kGap + BaseKeyboardH(); }
double BaseMouseW() { return std::round(BaseMouseH() * 16.0 / 9.0); }

} // namespace

void BaseSize(int type, double& w, double& h) {
    switch (type) {
        case kKeyboard:
            w = BaseKeyboardW();
            h = BaseKeyboardH();
            break;
        case kMouse:
            w = BaseMouseW();
            h = BaseMouseH();
            break;
        default:
            w = BaseKeyboardW();
            h = kPanelH;
            break;
    }
}

std::vector<Module>& Items() { return g_items; }

std::vector<Module> DefaultLayout() {
    std::vector<Module> v;
    const double kbW = BaseKeyboardW();
    const double kbH = BaseKeyboardH();
    const double mouseW = BaseMouseW();
    const double mouseH = BaseMouseH();
    const double contentW = 2 * kMargin + kbW + kGap + mouseW;
    const double contentH = 2 * kMargin + kPanelH + kGap + kbH;
    const double cx = contentW / 2.0;
    const double cy = contentH / 2.0;

    Module data;
    data.type = kData;
    data.variant = 0;
    data.x = kMargin - cx;
    data.y = kMargin - cy;

    Module kb;
    kb.type = kKeyboard;
    kb.variant = kKbWithToggle;
    kb.x = kMargin - cx;
    kb.y = kMargin + kPanelH + kGap - cy;

    Module mouse;
    mouse.type = kMouse;
    mouse.variant = kMouseSwitch;
    mouse.x = kMargin + kbW + kGap - cx;
    mouse.y = kMargin - cy;
    mouse.sx = 1.0;
    mouse.sy = 1.0;

    v.push_back(data);
    v.push_back(kb);
    v.push_back(mouse);
    return v;
}

void Load() {
    const std::wstring file = GetSettingsPath();
    const int n = IniGetInt(file, L"layout", L"count", -1);
    if (n <= 0) {
        g_items = DefaultLayout();
        return;
    }
    std::vector<Module> list;
    const int count = std::min(n, 64);
    for (int i = 0; i < count; ++i) {
        wchar_t sec[32];
        swprintf_s(sec, L"layout%d", i);
        Module m;
        m.type = IniGetInt(file, sec, L"type", 0);
        if (m.type < 0 || m.type >= kTypeCount) continue;
        const int vc = VariantCount(m.type);
        m.variant = vc > 0 ? std::clamp(IniGetInt(file, sec, L"variant", 0), 0, vc - 1) : 0;
        m.x = IniGetInt(file, sec, L"x", 0) / 100.0;
        m.y = IniGetInt(file, sec, L"y", 0) / 100.0;
        m.sx = std::clamp(IniGetInt(file, sec, L"sx", 1000) / 1000.0, kMinScale, kMaxScale);
        if (m.type == kKeyboard) {
            m.sy = m.sx;
        } else {
            m.sy = std::clamp(IniGetInt(file, sec, L"sy", 1000) / 1000.0, kMinScale, kMaxScale);
        }
        list.push_back(m);
    }
    g_items = list.empty() ? DefaultLayout() : list;
}

void Save() {
    const std::wstring file = GetSettingsPath();
    IniSetInt(file, L"layout", L"count", (int)g_items.size());
    for (size_t i = 0; i < g_items.size(); ++i) {
        const Module& m = g_items[i];
        wchar_t sec[32];
        swprintf_s(sec, L"layout%d", (int)i);
        IniSetInt(file, sec, L"type", m.type);
        IniSetInt(file, sec, L"variant", m.variant);
        IniSetInt(file, sec, L"x", (int)lround(m.x * 100.0));
        IniSetInt(file, sec, L"y", (int)lround(m.y * 100.0));
        IniSetInt(file, sec, L"sx", (int)lround(m.sx * 1000.0));
        IniSetInt(file, sec, L"sy", (int)lround(m.sy * 1000.0));
    }
}

const wchar_t* TypeName(int type) {
    switch (type) {
        case kKeyboard: return L"键盘热力图";
        case kMouse: return L"鼠标热力图";
        default: return L"按键数据";
    }
}

int VariantCount(int type) {
    if (type == kKeyboard) return 2;
    if (type == kMouse) return 3;
    return 0;
}

int DefaultVariant(int type) {
    (void)type;
    return 0;
}

const wchar_t* VariantName(int type, int variant) {
    if (type == kKeyboard) return variant == kKbPlain ? L"键盘热力图" : L"键盘热力图：鼠标切换";
    if (type == kMouse) {
        switch (variant) {
            case kMouseMove: return L"鼠标热力图：移动";
            case kMouseClick: return L"鼠标热力图：点击";
            default: return L"鼠标热力图：切换";
        }
    }
    return L"按键数据";
}

bool RectOf(const Module& m, Box& out) {
    double bw = 0, bh = 0;
    BaseSize(m.type, bw, bh);
    const double w = bw * m.sx;
    const double h = bh * m.sy;
    if (w <= 0 || h <= 0) return false;
    out.left = m.x;
    out.top = m.y;
    out.right = m.x + w;
    out.bottom = m.y + h;
    return true;
}

bool FrameOf(const Module& m, Box& out) {
    if (!RectOf(m, out)) return false;
    out.left -= kFrame;
    out.top -= kFrame;
    out.right += kFrame;
    out.bottom += kFrame;
    return true;
}

Box ContentBox() {
    Box b;
    bool any = false;
    for (const Module& m : g_items) {
        Box r;
        if (!RectOf(m, r)) continue;
        if (!any) {
            b = r;
            any = true;
        } else {
            b.left = std::min(b.left, r.left);
            b.top = std::min(b.top, r.top);
            b.right = std::max(b.right, r.right);
            b.bottom = std::max(b.bottom, r.bottom);
        }
    }
    if (!any) return Box{-kMargin, -kMargin, kMargin, kMargin};
    b.left -= kMargin;
    b.top -= kMargin;
    b.right += kMargin;
    b.bottom += kMargin;
    return b;
}

namespace {
// 双光标布局：按键数据 / 键盘（不带鼠标切换）/ 移动热力图 / 点击热力图
std::vector<Module> DoubleCursorLayout() {
    std::vector<Module> dm;
    Module data;
    data.type = kData;
    data.x = -1324.0;
    data.y = -276.0;
    dm.push_back(data);

    Module kb;
    kb.type = kKeyboard;
    kb.variant = kKbPlain;
    kb.x = -1324.0;
    kb.y = -146.0;
    dm.push_back(kb);

    Module mv;
    mv.type = kMouse;
    mv.variant = kMouseMove;
    mv.x = -1324.0;
    mv.y = 288.0;
    mv.sx = mv.sy = 0.829;
    dm.push_back(mv);

    Module ck;
    ck.type = kMouse;
    ck.variant = kMouseClick;
    ck.x = -494.63;
    ck.y = 288.42;
    ck.sx = ck.sy = 0.829;
    dm.push_back(ck);
    return dm;
}
} // namespace

std::vector<Preset> DefaultPresets() {
    std::vector<Preset> v;
    v.push_back(Preset{L"默认布局", DefaultLayout()});
    v.push_back(Preset{L"双光标布局", DoubleCursorLayout()});
    return v;
}

bool IsDefaultPresetName(const std::wstring& name) {
    return name == L"默认布局" || name == L"双光标布局" || name == L"双鼠标";
}

std::vector<Preset>& Presets() { return g_presets; }

bool AnyOverlap(const std::vector<Module>& items) {
    std::vector<Box> rects;
    rects.reserve(items.size());
    for (const Module& m : items) {
        Box r;
        if (FrameOf(m, r)) rects.push_back(r);
    }
    for (size_t i = 0; i < rects.size(); ++i) {
        for (size_t j = i + 1; j < rects.size(); ++j) {
            const Box& a = rects[i];
            const Box& b = rects[j];
            if (a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom)
                return true;
        }
    }
    return false;
}


namespace {
std::vector<Module> ReadPresetItems(const std::wstring& file, const wchar_t* base) {
    std::vector<Module> list;
    const int n = IniGetInt(file, base, L"count", 0);
    const int count = std::min(n, 64);
    for (int i = 0; i < count; ++i) {
        wchar_t sec[64];
        swprintf_s(sec, L"%ls_%d", base, i);
        Module m;
        m.type = IniGetInt(file, sec, L"type", 0);
        if (m.type < 0 || m.type >= kTypeCount) continue;
        const int vc = VariantCount(m.type);
        m.variant = vc > 0 ? std::clamp(IniGetInt(file, sec, L"variant", 0), 0, vc - 1) : 0;
        m.x = IniGetInt(file, sec, L"x", 0) / 100.0;
        m.y = IniGetInt(file, sec, L"y", 0) / 100.0;
        m.sx = std::clamp(IniGetInt(file, sec, L"sx", 1000) / 1000.0, kMinScale, kMaxScale);
        if (m.type == kKeyboard)
            m.sy = m.sx;
        else
            m.sy = std::clamp(IniGetInt(file, sec, L"sy", 1000) / 1000.0, kMinScale, kMaxScale);
        list.push_back(m);
    }
    return list;
}

void WritePresetItems(const std::wstring& file, const wchar_t* base,
                      const std::vector<Module>& items) {
    IniSetInt(file, base, L"count", (int)items.size());
    for (size_t i = 0; i < items.size(); ++i) {
        wchar_t sec[64];
        swprintf_s(sec, L"%ls_%d", base, (int)i);
        const Module& m = items[i];
        IniSetInt(file, sec, L"type", m.type);
        IniSetInt(file, sec, L"variant", m.variant);
        IniSetInt(file, sec, L"x", (int)lround(m.x * 100.0));
        IniSetInt(file, sec, L"y", (int)lround(m.y * 100.0));
        IniSetInt(file, sec, L"sx", (int)lround(m.sx * 1000.0));
        IniSetInt(file, sec, L"sy", (int)lround(m.sy * 1000.0));
    }
}
} // namespace

void LoadPresets() {
    const std::wstring file = GetSettingsPath();
    const int n = IniGetInt(file, L"presets", L"count", -1);
    if (n < 0) {
        g_presets = DefaultPresets();
        return;
    }
    std::vector<Preset> list;
    const int count = std::min(n, 64);
    for (int i = 0; i < count; ++i) {
        wchar_t key[32];
        swprintf_s(key, L"name%d", i);
        Preset p;
        p.name = IniGetStr(file, L"presets", key, L"");
        if (p.name.empty()) p.name = L"预设" + std::to_wstring(i + 1);
        wchar_t base[32];
        swprintf_s(base, L"preset%d", i);
        p.items = ReadPresetItems(file, base);
        list.push_back(std::move(p));
    }
    // 旧名字迁移，并保证两个内置预设始终存在（不能被删掉）
    for (auto& p : list)
        if (p.name == L"双鼠标") p.name = L"双光标布局";
    for (auto& p : list) {
        if (p.name == L"默认布局") p.items = DefaultLayout();
        if (p.name == L"双光标布局") p.items = DoubleCursorLayout();
    }
    bool hasDefault = false, hasDouble = false;
    for (const auto& p : list) {
        if (p.name == L"默认布局") hasDefault = true;
        if (p.name == L"双光标布局") hasDouble = true;
    }
    if (!hasDefault) list.insert(list.begin(), Preset{L"默认布局", DefaultLayout()});
    if (!hasDouble) list.push_back(Preset{L"双光标布局", DoubleCursorLayout()});
    g_presets = std::move(list);
}

void SavePresets() {
    const std::wstring file = GetSettingsPath();
    IniSetInt(file, L"presets", L"count", (int)g_presets.size());
    for (size_t i = 0; i < g_presets.size(); ++i) {
        wchar_t key[32];
        swprintf_s(key, L"name%d", (int)i);
        IniSetStr(file, L"presets", key, g_presets[i].name);
        wchar_t base[32];
        swprintf_s(base, L"preset%d", (int)i);
        WritePresetItems(file, base, g_presets[i].items);
    }
}

} // namespace panelayout
