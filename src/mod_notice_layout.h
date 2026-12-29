// Shared placement for per-mod startup notices.
// Each mod draws only its own notice. Use this same header in every mod so their
// notices stack down the top-right corner without overlapping.
#pragma once
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace modnotice {

// Sizes are in layout units; multiply by Scale(width, height).
constexpr float kWidth = 400;
constexpr float kHeight = 60;  // Every notice must fit inside this height.
constexpr float kGap = 10;
constexpr int kSlots = 8;

inline float Scale(float width, float height) {
    return std::min(std::clamp(height / 1080.0f, 0.75f, 2.0f), width * 0.45f / kWidth);
}

struct Origin {
    float x, y, scale;
};

inline Origin Place(int slot, float width, float height) {
    const float s = Scale(width, height);
    return {std::round(width - (kWidth + 40) * s), std::round(height * 0.06f + slot * (kHeight + kGap) * s), s};
}

class Slot {
public:
    Slot() = default;
    Slot(const Slot&) = delete;
    Slot& operator=(const Slot&) = delete;
    ~Slot() { Release(); }

    // Claims the first free slot in this process and returns its index.
    int Acquire() {
        if (index_ >= 0) return index_;
        for (int i = 0; i < kSlots; ++i) {
            const std::wstring name = L"Local\\Wf2ModNoticeV1-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                      std::to_wstring(i);
            HANDLE h = CreateEventW(nullptr, TRUE, FALSE, name.c_str());
            if (!h) break;
            if (GetLastError() == ERROR_ALREADY_EXISTS) {
                CloseHandle(h);
                continue;
            }
            handle_ = h;
            index_ = i;
            return index_;
        }
        index_ = kSlots - 1;
        return index_;
    }

    void Release() {
        if (handle_) CloseHandle(handle_);
        handle_ = nullptr;
        index_ = -1;
    }

private:
    HANDLE handle_ = nullptr;
    int index_ = -1;
};

} // namespace modnotice
