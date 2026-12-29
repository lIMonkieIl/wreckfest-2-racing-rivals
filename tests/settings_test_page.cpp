#include "settings_test_page.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "host.h"

namespace ms {
namespace {

TestState& S(void* c) { return *static_cast<TestState*>(c); }

Wf2Setting settings[2];
Wf2SettingsPage page;

} // namespace

void LoadTestState(TestState& s) {
    const int size = GetPrivateProfileIntW(L"Test", L"TestSize", 50, s.ini.c_str());
    s.size = static_cast<float>(std::clamp(size, 0, 100));
    s.highlight = GetPrivateProfileIntW(L"Test", L"TestHighlight", 0, s.ini.c_str()) != 0;
}

bool SaveTestState(const TestState& s) {
    wchar_t size[16];
    swprintf_s(size, L"%d", static_cast<int>(std::lround(s.size)));
    return WritePrivateProfileStringW(L"Test", L"TestSize", size, s.ini.c_str()) &&
           WritePrivateProfileStringW(L"Test", L"TestHighlight", s.highlight ? L"1" : L"0", s.ini.c_str());
}

const Wf2SettingsPage* CreateTestPage(TestState& state) {
    Wf2Setting& size = settings[0];
    size.kind = WF2_SETTING_SLIDER;
    size.label = "Test bar size";
    size.minimum = 0;
    size.maximum = 100;
    size.step = 5;
    size.get = [](void* c) { return S(c).size; };
    size.set = [](void* c, float v) { S(c).size = std::clamp(std::round(v / 5) * 5, 0.0f, 100.0f); };

    Wf2Setting& toggle = settings[1];
    toggle.kind = WF2_SETTING_TOGGLE;
    toggle.label = "Test highlight";
    toggle.minimum = 0;
    toggle.maximum = 1;
    toggle.step = 1;
    toggle.offText = "Off";
    toggle.onText = "On";
    toggle.get = [](void* c) { return S(c).highlight ? 1.0f : 0.0f; };
    toggle.set = [](void* c, float v) { S(c).highlight = v != 0; };

    page.version = WF2_MOD_SETTINGS_VERSION;
    page.size = sizeof(page);
    page.id = "SampleMod";
    page.title = "Sample Mod";
    page.context = &state;
    page.settingCount = 2;
    page.settings = settings;
    page.commit = [](void* c) {
        Log(SaveTestState(S(c)) ? "Saved test values." : "Could not save test values.");
    };
    page.preview = [](void* c, char* text, uint32_t n, float* fill, uint32_t* argb) {
        const TestState& s = S(c);
        std::snprintf(text, n, "Preview: %d%% wide, %s", static_cast<int>(s.size), s.highlight ? "orange (highlight on)" : "blue (highlight off)");
        *fill = s.size / 100.0f;
        *argb = s.highlight ? 0xFFFF8A1E : 0xFF3D9BFF;
    };
    return &page;
}

} // namespace ms
