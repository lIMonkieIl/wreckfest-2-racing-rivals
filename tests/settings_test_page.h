#pragma once
#include <filesystem>

#include "mod_settings_api.h"

namespace ms {

struct TestState {
    std::filesystem::path ini;
    float size = 50;
    bool highlight = false;
};

void LoadTestState(TestState& state);
bool SaveTestState(const TestState& state);
const Wf2SettingsPage* CreateTestPage(TestState& state);

} // namespace ms
