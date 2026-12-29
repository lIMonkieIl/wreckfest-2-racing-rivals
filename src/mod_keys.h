// Keyboard bindings shared by the Mod Settings host and the mods that use it.
// The low byte is a Windows virtual key code; 0 means unbound.
#pragma once
#include <string>

namespace modkeys {

constexpr int kCtrl = 0x100;
constexpr int kShift = 0x200;
constexpr int kAlt = 0x400;
constexpr int kModifiers = kCtrl | kShift | kAlt;

struct Named {
    int key;
    const char* name;
};

inline constexpr Named kNamed[] = {
    {0x20, "Space"}, {0x0D, "Enter"}, {0x09, "Tab"}, {0x08, "Backspace"},
    {0x25, "Left"}, {0x26, "Up"}, {0x27, "Right"}, {0x28, "Down"},
    {0x2D, "Insert"}, {0x2E, "Delete"}, {0x24, "Home"}, {0x23, "End"}, {0x21, "PageUp"}, {0x22, "PageDown"},
    {0x6A, "NumMultiply"}, {0x6B, "NumAdd"}, {0x6D, "NumSubtract"}, {0x6E, "NumDecimal"}, {0x6F, "NumDivide"},
    {0xBA, "Semicolon"}, {0xBB, "Equals"}, {0xBC, "Comma"}, {0xBD, "Minus"}, {0xBE, "Period"}, {0xBF, "Slash"},
    {0xC0, "Grave"}, {0xDB, "LeftBracket"}, {0xDC, "Backslash"}, {0xDD, "RightBracket"}, {0xDE, "Quote"},
    {0x14, "CapsLock"}, {0x13, "Pause"}, {0x91, "ScrollLock"},
};

inline std::string KeyName(int key) {
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return std::string(1, static_cast<char>(key));
    if (key >= 0x70 && key <= 0x87) return "F" + std::to_string(key - 0x70 + 1);
    if (key >= 0x60 && key <= 0x69) return "Num" + std::to_string(key - 0x60);
    for (const auto& n : kNamed)
        if (n.key == key) return n.name;
    return {};
}

inline int Key(int binding) { return binding & 0xFF; }

inline bool Valid(int binding) {
    return binding == 0 || (binding > 0 && (binding & ~(0xFF | kModifiers)) == 0 && !KeyName(Key(binding)).empty());
}

inline std::string Name(int binding) {
    if (!binding || !Valid(binding)) return {};
    std::string out;
    if (binding & kCtrl) out += "Ctrl+";
    if (binding & kShift) out += "Shift+";
    if (binding & kAlt) out += "Alt+";
    return out + KeyName(Key(binding));
}

} // namespace modkeys
