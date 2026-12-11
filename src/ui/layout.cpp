#include "ui/layout.h"

namespace kbl {

// 扫描码（Set 1）+ 扩展位（0x100）
static constexpr int K(int sc) { return sc; }
static constexpr int E(int sc) { return sc | 0x100; }

const std::vector<KeyDef>& Keys() {
    static const std::vector<KeyDef> keys = {
        // Esc...
        {L"Esc", K(0x01), 0.0f, 0.0f, 1.0f, 1.0f},
        {L"F1", K(0x3B), 2.0f, 0.0f, 1.0f, 1.0f},
        {L"F2", K(0x3C), 3.0f, 0.0f, 1.0f, 1.0f},
        {L"F3", K(0x3D), 4.0f, 0.0f, 1.0f, 1.0f},
        {L"F4", K(0x3E), 5.0f, 0.0f, 1.0f, 1.0f},
        {L"F5", K(0x3F), 6.5f, 0.0f, 1.0f, 1.0f},
        {L"F6", K(0x40), 7.5f, 0.0f, 1.0f, 1.0f},
        {L"F7", K(0x41), 8.5f, 0.0f, 1.0f, 1.0f},
        {L"F8", K(0x42), 9.5f, 0.0f, 1.0f, 1.0f},
        {L"F9", K(0x43), 11.0f, 0.0f, 1.0f, 1.0f},
        {L"F10", K(0x44), 12.0f, 0.0f, 1.0f, 1.0f},
        {L"F11", K(0x57), 13.0f, 0.0f, 1.0f, 1.0f},
        {L"F12", K(0x58), 14.0f, 0.0f, 1.0f, 1.0f},

        // 第一行右侧
        {L"PrtSc", E(0x37), NavX, 0.0f, 1.0f, 1.0f},
        {L"ScrLk", K(0x46), NavX + 1.0f, 0.0f, 1.0f, 1.0f},
        {L"Pause", K(0x45), NavX + 2.0f, 0.0f, 1.0f, 1.0f},

        //第二行
        {L"`", K(0x29), 0.0f, 1.0f, 1.0f, 1.0f},
        {L"1", K(0x02), 1.0f, 1.0f, 1.0f, 1.0f},
        {L"2", K(0x03), 2.0f, 1.0f, 1.0f, 1.0f},
        {L"3", K(0x04), 3.0f, 1.0f, 1.0f, 1.0f},
        {L"4", K(0x05), 4.0f, 1.0f, 1.0f, 1.0f},
        {L"5", K(0x06), 5.0f, 1.0f, 1.0f, 1.0f},
        {L"6", K(0x07), 6.0f, 1.0f, 1.0f, 1.0f},
        {L"7", K(0x08), 7.0f, 1.0f, 1.0f, 1.0f},
        {L"8", K(0x09), 8.0f, 1.0f, 1.0f, 1.0f},
        {L"9", K(0x0A), 9.0f, 1.0f, 1.0f, 1.0f},
        {L"0", K(0x0B), 10.0f, 1.0f, 1.0f, 1.0f},
        {L"-", K(0x0C), 11.0f, 1.0f, 1.0f, 1.0f},
        {L"=", K(0x0D), 12.0f, 1.0f, 1.0f, 1.0f},
        {L"Backspace", K(0x0E), 13.0f, 1.0f, 2.0f, 1.0f},

        // 第三行
        {L"Tab", K(0x0F), 0.0f, 2.0f, 1.5f, 1.0f},
        {L"Q", K(0x10), 1.5f, 2.0f, 1.0f, 1.0f},
        {L"W", K(0x11), 2.5f, 2.0f, 1.0f, 1.0f},
        {L"E", K(0x12), 3.5f, 2.0f, 1.0f, 1.0f},
        {L"R", K(0x13), 4.5f, 2.0f, 1.0f, 1.0f},
        {L"T", K(0x14), 5.5f, 2.0f, 1.0f, 1.0f},
        {L"Y", K(0x15), 6.5f, 2.0f, 1.0f, 1.0f},
        {L"U", K(0x16), 7.5f, 2.0f, 1.0f, 1.0f},
        {L"I", K(0x17), 8.5f, 2.0f, 1.0f, 1.0f},
        {L"O", K(0x18), 9.5f, 2.0f, 1.0f, 1.0f},
        {L"P", K(0x19), 10.5f, 2.0f, 1.0f, 1.0f},
        {L"[", K(0x1A), 11.5f, 2.0f, 1.0f, 1.0f},
        {L"]", K(0x1B), 12.5f, 2.0f, 1.0f, 1.0f},
        {L"\\", K(0x2B), 13.5f, 2.0f, 1.5f, 1.0f},

        // 第四行
        {L"CapsLock", K(0x3A), 0.0f, 3.0f, 1.75f, 1.0f},
        {L"A", K(0x1E), 1.75f, 3.0f, 1.0f, 1.0f},
        {L"S", K(0x1F), 2.75f, 3.0f, 1.0f, 1.0f},
        {L"D", K(0x20), 3.75f, 3.0f, 1.0f, 1.0f},
        {L"F", K(0x21), 4.75f, 3.0f, 1.0f, 1.0f},
        {L"G", K(0x22), 5.75f, 3.0f, 1.0f, 1.0f},
        {L"H", K(0x23), 6.75f, 3.0f, 1.0f, 1.0f},
        {L"J", K(0x24), 7.75f, 3.0f, 1.0f, 1.0f},
        {L"K", K(0x25), 8.75f, 3.0f, 1.0f, 1.0f},
        {L"L", K(0x26), 9.75f, 3.0f, 1.0f, 1.0f},
        {L";", K(0x27), 10.75f, 3.0f, 1.0f, 1.0f},
        {L"'", K(0x28), 11.75f, 3.0f, 1.0f, 1.0f},
        {L"Enter", K(0x1C), 12.75f, 3.0f, 2.25f, 1.0f},

        // 第五行
        {L"Shift", K(0x2A), 0.0f, 4.0f, 2.25f, 1.0f},
        {L"Z", K(0x2C), 2.25f, 4.0f, 1.0f, 1.0f},
        {L"X", K(0x2D), 3.25f, 4.0f, 1.0f, 1.0f},
        {L"C", K(0x2E), 4.25f, 4.0f, 1.0f, 1.0f},
        {L"V", K(0x2F), 5.25f, 4.0f, 1.0f, 1.0f},
        {L"B", K(0x30), 6.25f, 4.0f, 1.0f, 1.0f},
        {L"N", K(0x31), 7.25f, 4.0f, 1.0f, 1.0f},
        {L"M", K(0x32), 8.25f, 4.0f, 1.0f, 1.0f},
        {L",", K(0x33), 9.25f, 4.0f, 1.0f, 1.0f},
        {L".", K(0x34), 10.25f, 4.0f, 1.0f, 1.0f},
        {L"/", K(0x35), 11.25f, 4.0f, 1.0f, 1.0f},
        {L"Shift", K(0x36), 12.25f, 4.0f, 2.75f, 1.0f},

        // 第六行
        {L"Ctrl", K(0x1D), 0.0f, 5.0f, 1.25f, 1.0f},
        {L"Win", E(0x5B), 1.25f, 5.0f, 1.25f, 1.0f},
        {L"Alt", K(0x38), 2.5f, 5.0f, 1.25f, 1.0f},
        {L"Space", K(0x39), 3.75f, 5.0f, 6.25f, 1.0f},
        {L"Alt", E(0x38), 10.0f, 5.0f, 1.25f, 1.0f},
        {L"Win", E(0x5C), 11.25f, 5.0f, 1.25f, 1.0f},
        {L"Menu", E(0x5D), 12.5f, 5.0f, 1.25f, 1.0f},
        {L"Ctrl", E(0x1D), 13.75f, 5.0f, 1.25f, 1.0f},

        // 六大金刚
        {L"Ins", E(0x52), NavX, 1.0f, 1.0f, 1.0f},
        {L"Home", E(0x47), NavX + 1.0f, 1.0f, 1.0f, 1.0f},
        {L"PgUp", E(0x49), NavX + 2.0f, 1.0f, 1.0f, 1.0f},
        {L"Del", E(0x53), NavX, 2.0f, 1.0f, 1.0f},
        {L"End", E(0x4F), NavX + 1.0f, 2.0f, 1.0f, 1.0f},
        {L"PgDn", E(0x51), NavX + 2.0f, 2.0f, 1.0f, 1.0f},

        // 方向键
        {L"Up", E(0x48), NavX + 1.0f, 4.0f, 1.0f, 1.0f},
        {L"Left", E(0x4B), NavX, 5.0f, 1.0f, 1.0f},
        {L"Down", E(0x50), NavX + 1.0f, 5.0f, 1.0f, 1.0f},
        {L"Right", E(0x4D), NavX + 2.0f, 5.0f, 1.0f, 1.0f},

        //小键盘
        {L"NumLock", E(0x45), NumX, 1.0f, 1.0f, 1.0f},
        {L"/", E(0x35), NumX + 1.0f, 1.0f, 1.0f, 1.0f},
        {L"*", K(0x37), NumX + 2.0f, 1.0f, 1.0f, 1.0f},
        {L"-", K(0x4A), NumX + 3.0f, 1.0f, 1.0f, 1.0f},
        {L"7", K(0x47), NumX, 2.0f, 1.0f, 1.0f},
        {L"8", K(0x48), NumX + 1.0f, 2.0f, 1.0f, 1.0f},
        {L"9", K(0x49), NumX + 2.0f, 2.0f, 1.0f, 1.0f},
        {L"+", K(0x4E), NumX + 3.0f, 2.0f, 1.0f, 2.0f},
        {L"4", K(0x4B), NumX, 3.0f, 1.0f, 1.0f},
        {L"5", K(0x4C), NumX + 1.0f, 3.0f, 1.0f, 1.0f},
        {L"6", K(0x4D), NumX + 2.0f, 3.0f, 1.0f, 1.0f},
        {L"1", K(0x4F), NumX, 4.0f, 1.0f, 1.0f},
        {L"2", K(0x50), NumX + 1.0f, 4.0f, 1.0f, 1.0f},
        {L"3", K(0x51), NumX + 2.0f, 4.0f, 1.0f, 1.0f},
        {L"Enter", E(0x1C), NumX + 3.0f, 4.0f, 1.0f, 2.0f},
        {L"0", K(0x52), NumX, 5.0f, 2.0f, 1.0f},
        {L".", K(0x53), NumX + 2.0f, 5.0f, 1.0f, 1.0f},
    };
    return keys;
}

std::wstring KeyName(int id) {
    for (const auto& k : Keys())
        if (k.id == id) return k.label;
    wchar_t buf[32];
    if (id & 0x100)
        swprintf_s(buf, L"Ext+0x%02X", id & 0xFF);
    else
        swprintf_s(buf, L"Sc 0x%02X", id & 0xFF);
    return buf;
}

} // namespace kbl
