// Shared C interface between a Wreckfest 2 mod and the Mod Settings host.
//
// A mod that wants its own category tab in the game's Settings screen exports
//   extern "C" __declspec(dllexport) const Wf2SettingsPage* Wf2ModSettings_GetPage(uint32_t hostVersion);
// and returns a page, or nullptr if it cannot support hostVersion.
//
// Any mod may compile in the host. Only one host runs per game process; the
// others remain plain page providers. The host finds pages by looking for
// this export in every loaded module.
//
// Keep WF2_MOD_SETTINGS_VERSION and the layout of these structures unchanged, so that
// mods built separately can share one host.
//
// All callbacks run on the game's UI thread.
#pragma once
#include <stdint.h>

#define WF2_MOD_SETTINGS_VERSION 3u
#define WF2_MOD_SETTINGS_EXPORT "Wf2ModSettings_GetPage"

enum Wf2SettingKind : uint32_t {
    WF2_SETTING_SLIDER = 1,
    WF2_SETTING_TOGGLE = 2,
    // Cycles through whole numbers from minimum to maximum. format gives each value's text.
    WF2_SETTING_CHOICE = 3,
    // A button. set is called with 1. get is optional; onText or format gives the content text.
    WF2_SETTING_ACTION = 4,
    // A section heading inside the page. Only label is used.
    WF2_SETTING_HEADING = 5,
    // A keyboard binding. get and set use a value made of a Windows virtual key
    // code plus the WF2_KEY_* flags. 0 is unbound. minimum is the default binding.
    WF2_SETTING_BINDING = 6,
};

enum Wf2KeyModifier : uint32_t {
    WF2_KEY_CTRL = 0x100,
    WF2_KEY_SHIFT = 0x200,
    WF2_KEY_ALT = 0x400,
};

struct Wf2Setting {
    uint32_t kind;       // Wf2SettingKind
    const char* label;   // Row label.
    float minimum;       // Slider or choice range. Toggles use 0 and 1.
    float maximum;
    float step;
    const char* offText; // Toggle text.
    const char* onText;
    void (*format)(void* context, float value, char* out, uint32_t size); // Slider text. Optional.
    float (*get)(void* context);
    void (*set)(void* context, float value); // Applied immediately while the page is open.
};

struct Wf2SettingsPage {
    uint32_t version;    // WF2_MOD_SETTINGS_VERSION
    uint32_t size;       // sizeof(Wf2SettingsPage)
    const char* id;      // Unique stable identifier.
    const char* title;   // Name of this mod's category tab, shown in capitals.
    void* context;
    uint32_t settingCount;
    const Wf2Setting* settings;
    void (*commit)(void* context); // Called when the player leaves Settings. Optional.

    // Optional status strip shown under this mod's rows.
    void (*preview)(void* context, char* text, uint32_t size, float* fill, uint32_t* argb);
};

typedef const Wf2SettingsPage* (*Wf2ModSettingsGetPage)(uint32_t hostVersion);
