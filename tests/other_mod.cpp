// A stand-in for another mod that uses the same rendering hooks and settings host.
#include <windows.h>

#include <atomic>

#include "game_host.h"
#include "imgui.h"
#include "mod_notice_layout.h"
#include "mod_settings_api.h"
#include "platform.h"
#include "renderer.h"

namespace {
float binding = 'S' | WF2_KEY_CTRL | WF2_KEY_SHIFT;
Wf2Setting settings[1];
Wf2SettingsPage page;
std::atomic<unsigned> frames{0};
modnotice::Slot notice;

void Draw(HWND, float width, float height) {
    ++frames;
    // A small mark in the bottom-right corner.
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(width - 24, height - 24), ImVec2(width - 8, height - 8),
                                                  IM_COL32(40, 200, 90, 255));
    rivals::SetRendererInput(false, false);
}
} // namespace

extern "C" __declspec(dllexport) const Wf2SettingsPage* Wf2ModSettings_GetPage(uint32_t hostVersion) {
    if (hostVersion != WF2_MOD_SETTINGS_VERSION) return nullptr;
    Wf2Setting& s = settings[0];
    s.kind = WF2_SETTING_BINDING;
    s.label = "Open menu";
    s.minimum = 'S' | WF2_KEY_CTRL | WF2_KEY_SHIFT;
    s.get = [](void*) { return binding; };
    s.set = [](void*, float value) { binding = value; };
    page.version = WF2_MOD_SETTINGS_VERSION;
    page.size = sizeof(Wf2SettingsPage);
    page.id = "OtherMod";
    page.title = "Other Mod";
    page.settingCount = 1;
    page.settings = settings;
    return &page;
}

extern "C" __declspec(dllexport) BOOL __stdcall OtherMod_Start(const wchar_t* directory) {
    rivals::InitLog(directory);
    rivals::SetRendererTestInput();
    return rivals::InstallRenderer(Draw) ? TRUE : FALSE;
}

extern "C" __declspec(dllexport) unsigned __stdcall OtherMod_Frames() { return frames; }

extern "C" __declspec(dllexport) int __stdcall OtherMod_Notice(BOOL show) {
    if (show) return notice.Acquire();
    notice.Release();
    return -1;
}

extern "C" __declspec(dllexport) void __stdcall OtherMod_Stop() { rivals::ShutdownRenderer(); }

extern "C" __declspec(dllexport) BOOL __stdcall OtherMod_Host(HMODULE exe, HMODULE noesis) {
    return ms::StartGameHostFor(exe, noesis) ? TRUE : FALSE;
}

extern "C" __declspec(dllexport) BOOL __stdcall OtherMod_HostAvailable() {
    return ms::GameHostAvailable() ? TRUE : FALSE;
}
