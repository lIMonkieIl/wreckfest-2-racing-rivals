#include <filesystem>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

#include "game_host.h"
#include "host.h"
#include "platform.h"
#include "settings_page.h"
#include "settings_test_page.h"

using namespace ms;

namespace {
int failures = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

HMODULE noesis;
double clock_ = 0;
const char* ns = R"(xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml")";
const Wf2SettingsPage* exported = nullptr;
std::vector<std::string> logs;

template <class T> T Fn(const char* name) {
    FARPROC p = GetProcAddress(noesis, name);
    if (!p) { std::printf("Missing %s\n", name); std::exit(1); }
    return reinterpret_cast<T>(p);
}

// Noesis accessors needed only by the tests.
struct Probe {
    const char* (*text)(Obj);
    float (*maximum)(Obj);
    int (*selected)(Obj);
    bool (*enabled)(Obj);
    void Load() {
        text = Fn<decltype(text)>("?GetText@TextBlock@Noesis@@QEBAPEBDXZ");
        maximum = Fn<decltype(maximum)>("?GetMaximum@RangeBase@Noesis@@QEBAMXZ");
        selected = Fn<decltype(selected)>("?GetSelectedIndex@Selector@Noesis@@QEBAHXZ");
        enabled = Fn<decltype(enabled)>("?GetIsEnabled@UIElement@Noesis@@QEBA_NXZ");
    }
} probe;

template <class T> T Export(HMODULE m, const char* name) {
    auto f = reinterpret_cast<T>(GetProcAddress(m, name));
    if (!f) { std::printf("Missing export %s\n", name); std::exit(1); }
    return f;
}

HMODULE LoadMod(const std::filesystem::path& from, const std::filesystem::path& dir) {
    std::filesystem::create_directories(dir);
    std::filesystem::copy_file(from, dir / from.filename(), std::filesystem::copy_options::overwrite_existing);
    HMODULE m = LoadLibraryW((dir / from.filename()).c_str());
    if (!m) { std::printf("Could not load %ls\n", from.c_str()); std::exit(1); }
    return m;
}

const Wf2Setting* Setting(const Wf2SettingsPage* page, const char* label) {
    for (uint32_t i = 0; i < page->settingCount; ++i)
        if (std::strcmp(page->settings[i].label, label) == 0) return &page->settings[i];
    std::printf("Missing setting %s\n", label);
    std::exit(1);
}

struct View {
    Obj content = nullptr, view = nullptr;
    explicit View(const std::string& xaml) {
        ui.parseXaml(&content, xaml.c_str());
        if (!content) { std::printf("parse failed\n"); std::exit(1); }
        Fn<Obj* (*)(Obj*, Obj)>("?CreateView@GUI@Noesis@@YA?AV?$Ptr@UIView@Noesis@@@2@PEAVFrameworkElement@2@@Z")(&view, content);
        auto t = *static_cast<void***>(view);
        reinterpret_cast<void (*)(void*, int, int)>(t[6])(view, 1920, 1080);
        Update();
    }
    void Update() {
        auto t = *static_cast<void***>(view);
        clock_ += 0.1;
        reinterpret_cast<bool (*)(void*, double)>(t[37])(view, clock_);
    }
    Obj Find(const char* name) {
        Obj found = nullptr;
        WalkLogical(content, [&](Obj o, int) {
            if (found) return false;
            const char* n = ui.name(o);
            if (n && !std::strcmp(n, name)) found = o;
            return !found;
        });
        return found;
    }
};

void Run(Host& h, View& v, int frames = 4) {
    for (int i = 0; i < frames; ++i) {
        h.Tick(v.content);
        v.Update();
    }
}

void Click(Obj button, Obj param = nullptr) {
    Ref cmd = GetObject(button, FindProp(button, "Command"));
    CHECK(cmd);
    if (!cmd) return;
    void* i = ICommandOf(cmd.get());
    auto t = *static_cast<void***>(i);
    CHECK(reinterpret_cast<bool (*)(void*, Obj)>(t[4])(i, param));
    reinterpret_cast<void (*)(void*, Obj)>(t[5])(i, param);
}

Obj FindIn(Obj root, const char* type) {
    Obj found = nullptr;
    WalkLogical(root, [&](Obj o, int) {
        if (!found && TypeName(o) == type) found = o;
        return !found;
    });
    return found;
}

const ControlSet stand_ins{"Button", "Slider", "RepeatButton", "ScrollViewer", "ItemsControl", "Button"};
} // namespace

extern "C" __declspec(dllexport) const Wf2SettingsPage* Wf2ModSettings_GetPage(uint32_t v) {
    return exported && v == exported->version ? exported : nullptr;
}

int main(int argc, char** argv) {
    if (argc < 4) return 1;
    std::filesystem::path dll = argv[1];
    std::filesystem::path work = std::filesystem::absolute(argv[2]) / std::to_string(GetCurrentProcessId());
    std::filesystem::path rivalsPlugin = argv[3];
    std::filesystem::path otherPlugin = argc > 4 ? std::filesystem::path(argv[4]) : std::filesystem::path{};
    const bool otherFirst = argc > 5 && std::string(argv[5]) == "other-first";
    std::filesystem::create_directories(work);
    if (!std::filesystem::exists(dll)) {
        std::printf("Noesis.dll not found; skipped.\n");
        return 0;
    }
    noesis = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!noesis) return 1;
    SetLogger([](const char* l) { logs.emplace_back(l); std::printf("  %s\n", l); });

    CHECK(!StartGameHost());
    CHECK(!GameHostAvailable());
    Fn<void (*)()>("?Init@Noesis@@YAXXZ")();
    std::string missing;
    const bool loaded = ui.Load(noesis, missing);
    if (!loaded) {
        std::printf("Missing export %s\n", missing.c_str());
        return 1;
    }
    ui.LoadTypes();
    probe.Load();

    {
        ErrorGuard guard([](const char* l) { CHECK(false); std::printf("  error %s\n", l); });
        Ref s = Parse(std::string("<StackPanel ") + ns + R"( Orientation="Vertical"/>)");
        CHECK(ui.orientation(s.get()) == 1);
        Ref c = Parse(std::string("<Border ") + ns + R"( Visibility="Collapsed" HorizontalAlignment="Left" VerticalAlignment="Top"/>)");
        CHECK(ui.visibility(c.get()) == kVisibilityCollapsed);
        CHECK(GetText(c.get(), "Visibility") == "Collapsed");
        Ref h = Parse(std::string("<Border ") + ns + R"( Visibility="Hidden"/>)");
        CHECK(ui.visibility(h.get()) == kVisibilityHidden);
        Ref tb = Create("TextBlock");
        CHECK(SetText(tb.get(), "Text", "a string long enough to be stored on the heap"));
        CHECK(GetText(tb.get(), "Text") == "a string long enough to be stored on the heap");
        CHECK(SetBool(tb.get(), "Focusable", true));
        CHECK(GetText(tb.get(), "Focusable") == "True");
        CHECK(!SetText(tb.get(), "Nope", "x"));
        Ref cmd0 = Ref::Adopt(CreateCommand([](Obj) {}));
        CHECK(!SetObject(tb.get(), "Text", cmd0.get()));

        int calls = 0;
        {
            Ref cmd = Ref::Adopt(CreateCommand([&](Obj) { ++calls; }));
            void* i = ICommandOf(cmd.get());
            reinterpret_cast<void (*)(void*, Obj)>((*static_cast<void***>(i))[5])(i, nullptr);
            Ref b = Create("Button");
            ui.setCommand(b.get(), i);
        }
        CHECK(calls == 1);

        // The XAML path used for game controls resolves a clr-namespace alias.
        auto rt = Fn<Type (*)(const char*, void* (*)(std::uint32_t), void (*)(void*))>(
            "?RegisterType@Reflection@Noesis@@YAPEAVType@2@PEBDP6APEAV32@VSymbol@2@@ZP6AXPEAV32@@Z@Z");
        Type t = rt("Wf2Menu.SettingsSlider",
                    [](std::uint32_t s) -> void* {
                        void* m = Fn<void* (*)(std::size_t)>("??2TypeClass@Noesis@@SAPEAX_K@Z")(0x68);
                        Fn<void* (*)(void*, std::uint32_t, bool)>("??0TypeClassBuilder@Noesis@@QEAA@VSymbol@1@_N@Z")(m, s, false);
                        return m;
                    },
                    [](void* b) { Fn<void (*)(void*, Type)>("?AddBase@TypeClassBuilder@Noesis@@QEAAXPEBVTypeClass@2@@Z")(b, ui.slider); });
        Fn<void (*)(Type, Obj (*)(std::uint32_t))>("?RegisterComponent@Noesis@@YAXPEBVTypeClass@1@P6APEAVBaseComponent@1@VSymbol@1@@Z@Z")(
            t, [](std::uint32_t) -> Obj {
                Obj o = nullptr;
                ui.createComponent(&o, ui.addString("Slider"));
                return o;
            });
        Ref alias = Parse(std::string("<m:SettingsSlider ") + ns + R"( xmlns:m="clr-namespace:Wf2Menu"/>)");
        CHECK(Is(alias.get(), ui.slider));
    }

    TestState state;
    state.ini = work / "SampleMod.ini";
    std::filesystem::remove(state.ini);
    LoadTestState(state);
    exported = CreateTestPage(state);
    CHECK(ValidPage(exported));
    auto pages = DiscoverPages();
    CHECK(pages.size() == 1 && pages[0] == exported);
    Wf2SettingsPage bad = *exported;
    bad.version = 99;
    CHECK(!ValidPage(&bad));

    auto itemCount = [](Obj tabs) { return ui.itemCount(static_cast<char*>(ui.items(tabs)) + 0x18); };
    auto itemAt = [](Obj tabs, unsigned i) { Obj o = nullptr; ui.itemAt(ui.items(tabs), &o, i); return Ref::Adopt(o); };

    {
        Ref s = Parse(std::string("<Border ") + ns + R"( HorizontalAlignment="Left"/>)");
        CHECK(ui.hAlign(s.get()) == 0);
    }

    Host h(stand_ins);
    h.settleFrames = 2;
    h.SetPages(pages);
    View v(std::string("<Page ") + ns + R"x(><Grid x:Name="Root">
      <Grid.Resources>
        <Style x:Key="PagePanel" TargetType="StackPanel"><Setter Property="Width" Value="800"/><Setter Property="VerticalAlignment" Value="Top"/></Style>
        <Style TargetType="ScrollViewer"><Setter Property="HorizontalAlignment" Value="Left"/></Style>
      </Grid.Resources>
      <TabControl x:Name="SettingsTabControl" SelectedIndex="0">
        <TabControl.Template><ControlTemplate TargetType="TabControl"><StackPanel>
          <StackPanel Orientation="Horizontal" IsItemsHost="True"/>
          <ContentPresenter x:Name="PART_SelectedContentHost" ContentSource="SelectedContent"/>
        </StackPanel></ControlTemplate></TabControl.Template>
        <TabItem Header="GAMEPLAY" Tag="General"><ScrollViewer x:Name="Scroll"><StackPanel x:Name="General" Style="{StaticResource PagePanel}">
          <RepeatButton x:Name="Hud" CommandParameter="{Binding ShowHud}"/>
          <Slider x:Name="Zoom" Value="{Binding MinimapZoom}"/>
        </StackPanel></ScrollViewer></TabItem>
        <TabItem Header="BINDINGS" Tag="InputBindings"><ScrollViewer><StackPanel Style="{StaticResource PagePanel}"><Button/></StackPanel></ScrollViewer></TabItem>
      </TabControl>
      <ItemsControl x:Name="Footer" VerticalAlignment="Bottom">
        <ItemsControl.ItemsPanel><ItemsPanelTemplate><StackPanel Orientation="Horizontal" IsItemsHost="True"/></ItemsPanelTemplate></ItemsControl.ItemsPanel>
        <Button Content="SELECT" Visibility="Collapsed"/><Button Content="BACK"/>
      </ItemsControl>
    </Grid></Page>)x");
    Run(h, v, 6);
    Obj tabs = v.Find("SettingsTabControl");
    CHECK(h.Tab() && h.Page());
    CHECK(itemCount(tabs) == 3);
    CHECK(itemAt(tabs, 2).get() == h.Tab());
    CHECK(ToString(ui.header(h.Tab())) == "SAMPLE MOD");
    CHECK(!GetObject(h.Tab(), FindProp(h.Tab(), "Tag")));
    CHECK(probe.selected(tabs) == 0);
    CHECK(ui.style(h.Page()) == ui.style(v.Find("General")));
    CHECK(ChildCount(v.Find("General")) == 2);
    CHECK(h.RowCount() == 2);
    CHECK(ChildAt(h.Page(), 0) == h.RowAt(0));
    CHECK(!h.Footer(kFooterSelect) && itemCount(v.Find("Footer")) == 2);
    for (std::size_t i = 0; i < h.RowCount(); ++i) {
        const char* n = ui.name(h.RowAt(i));
        CHECK(!n || !*n);
    }
    CHECK(!h.Open());

    ui.setSelected(tabs, 2);
    Run(h, v);
    CHECK(h.Open());
    CHECK(ui.isVisible(h.Page()));
    CHECK(ui.actualWidth(h.Page()) == 800);
    Obj scroller = ui.content(h.Tab());
    CHECK(ui.style(scroller) && ui.style(scroller) == ui.style(v.Find("Scroll")));
    CHECK(ui.hAlign(scroller) == 0);
    Obj kb = ui.keyboard(v.content);
    Obj slider = h.RowAt(0);
    CHECK(ui.focused(kb) == slider);
    CHECK(ui.value(slider) == 50 && probe.maximum(slider) == 100);
    Obj bar = v.Find("ModPreviewBar");
    const float before = ui.width(bar);
    ui.setValue(slider, 80);
    Run(h, v);
    CHECK(state.size == 80);
    CHECK(ui.width(bar) > before);
    CHECK(std::string(probe.text(v.Find("ModPreviewText"))).find("80%") != std::string::npos);

    Obj toggle = h.RowAt(1);
    auto boxedInt = [](int n) {
        Ref b = Parse(std::string("<Border ") + ns + " Grid.Row=\"" + std::to_string(n) + "\"/>");
        return GetObject(b.get(), ui.ExportedProp("?RowProperty@Grid@Noesis@@2PEBVDependencyProperty@2@EB"));
    };
    Ref zero = boxedInt(0);
    Ref one = boxedInt(1);
    Click(toggle, zero.get());
    Run(h, v);
    CHECK(!state.highlight);
    Click(toggle, one.get());
    Run(h, v);
    CHECK(state.highlight);
    std::string color = GetText(GetObject(bar, FindProp(bar, "Background")).get(), "Color");
    CHECK(color.find("FF8A1E") != std::string::npos || color.find("ff8a1e") != std::string::npos);

    ui.setSelected(tabs, 1);
    Run(h, v);
    CHECK(!h.Open());
    CHECK(logs.back() == "Left the SAMPLE MOD category.");
    TestState saved;
    saved.ini = state.ini;
    LoadTestState(saved);
    CHECK(saved.size == 80 && saved.highlight);

    ui.setSelected(tabs, 2);
    Run(h, v);
    CHECK(h.Open() && ui.focused(kb) == slider);
    ui.setValue(slider, 60);
    h.Detach();
    v.Update();
    CHECK(itemCount(tabs) == 2);
    TestState again;
    again.ini = state.ini;
    LoadTestState(again);
    CHECK(again.size == 60 && again.highlight);

    // Reopening Settings starts again from the same values.
    Run(h, v);
    CHECK(itemCount(tabs) == 3 && h.Tab() && ui.value(h.RowAt(0)) == 60);
    h.Detach();
    CHECK(itemCount(tabs) == 2);

    {
        using namespace rivals;
        Config config;
        config.panelX = 0.123f;
        int commits = 0;
        const auto ini = work / "RacingRivals.ini";
        SettingsPage rivals({[&] { return config; }, [&](const Config& c) { config = c; },
                             [&] {
                                 ++commits;
                                 std::string error;
                                 CHECK(SaveConfig(ini, config, error));
                             }});
        const Wf2SettingsPage* page = rivals.Page();
        CHECK(ValidPage(page));
        Wf2SettingsPage old = *page;
        old.version = WF2_MOD_SETTINGS_VERSION - 1;
        CHECK(!ValidPage(&old));
        exported = page;
        auto found = DiscoverPages();
        CHECK(found.size() == 1 && found[0] == page);
        exported = CreateTestPage(state);
        h.SetPages({page, exported});
        Run(h, v);
        ui.setSelected(tabs, 2);
        Run(h, v);
        CHECK(h.Open());
        CHECK(h.TabCount() == 2 && itemCount(tabs) == 4);
        CHECK(ToString(ui.header(h.Tab(0))) == "RACING RIVALS");
        CHECK(ToString(ui.header(h.Tab(1))) == "SAMPLE MOD");
        CHECK(ui.focused(kb) == h.RowAt(0));
        CHECK(GetText(ChildAt(h.Page(0), 0), "Content") == "ENABLED");
        CHECK(GetText(ChildAt(h.Page(0), 1), "Content") == "RIVALS");
        CHECK(GetText(ChildAt(h.Page(0), 1), "Focusable") == "False");
        CHECK(ChildAt(h.Page(1), 0) == FindIn(h.Page(1), "Slider"));
        CHECK(config.panelX == 0.123f); // Opening the settings leaves a dragged position alone.

        auto row = [&](const char* label) -> Obj {
            std::size_t index = 0;
            for (uint32_t i = 0; i < page->settingCount; ++i) {
                const auto& s = page->settings[i];
                if (s.kind == WF2_SETTING_HEADING) continue;
                if (std::strcmp(s.label, label) == 0) return h.RowAt(index);
                ++index;
            }
            CHECK(false);
            return nullptr;
        };
        Ref minus = Parse(std::string("<Control ") + ns + R"( TabIndex="-1"/>)");
        Ref negative = GetObject(minus.get(), FindProp(minus.get(), "TabIndex"));
        CHECK(negative);
        auto step = [&](const char* label, Ref& direction) {
            Click(row(label), direction.get());
            Run(h, v, 2);
        };
        step("Minimap rival markers", one);
        CHECK(!config.minimapMarkers);
        step("Choose rivals from", negative);
        CHECK(config.autoSource == AutoSource::Combined);
        step("Choose rivals from", one);
        CHECK(config.autoSource == AutoSource::Received);
        step("Startup mod notice", one);
        CHECK(config.startupNotice == StartupNotice::FailuresOnly);
        ui.setValue(row("Completion damage"), 0);
        ui.setValue(row("Size"), 150);
        Run(h, v, 2);
        CHECK(config.completionDamage == 0 && std::fabs(config.scale - 1.5f) < 0.001f);
        Click(row("Panel position"));
        Run(h, v, 2);
        CHECK(config.panelX == Config{}.panelX);
        CHECK(probe.maximum(row("Manual rival limit")) == 5 && probe.maximum(row("Automatic rival limit")) == 5);
        CHECK(ui.value(row("Manual rival limit")) == 2 && ui.value(row("Automatic rival limit")) == 1);

        Obj footer = v.Find("Footer");
        CHECK(itemCount(footer) == 5);
        CHECK(itemAt(footer, 1).get() == h.Footer(kFooterSelect));
        CHECK(itemAt(footer, 3).get() == h.Footer(kFooterUnbind));
        CHECK(itemAt(footer, 4).get() == h.Footer(kFooterReset));
        CHECK(ui.visibility(h.Footer(kFooterUnbind)) == kVisibilityVisible);

        std::set<int> down;
        h.keyDown = [&](int key) { return down.count(key) != 0; };
        auto press = [&](std::initializer_list<int> keys) {
            down = keys;
            Run(h, v, 2);
            down.clear();
            Run(h, v, 2);
        };
        // The key that opened the popup must be released first.
        down = {VK_RETURN};
        Click(row("Add driver ahead"));
        Run(h, v, 3);
        CHECK(h.Capturing() && h.Popup());
        CHECK(std::string(probe.text(v.Find("ModBindingTitle"))) == "Add driver ahead");
        CHECK(!probe.enabled(h.Footer(kFooterReset)));
        down.clear();
        Run(h, v, 2);
        down = {VK_CONTROL, VK_MENU, 'Q'};
        Run(h, v, 2);
        CHECK(h.Capturing() && config.aheadKey == DefaultBinding('J'));
        down.clear();
        Run(h, v, 2);
        CHECK(!h.Capturing() && !v.Find("ModBindingPopup"));
        CHECK(config.aheadKey == ('Q' | WF2_KEY_CTRL | WF2_KEY_ALT));
        CHECK(ui.focused(kb) == row("Add driver ahead"));

        Click(h.Footer(kFooterSelect));
        Run(h, v, 2);
        CHECK(h.Capturing());
        press({VK_ESCAPE});
        CHECK(!h.Capturing() && config.aheadKey == ('Q' | WF2_KEY_CTRL | WF2_KEY_ALT));

        Click(row("Add driver behind"));
        Run(h, v, 2);
        press({VK_CONTROL, VK_MENU, 'Q'});
        CHECK(config.behindKey == ('Q' | WF2_KEY_CTRL | WF2_KEY_ALT) && config.aheadKey == 0);
        Click(row("Open rivals menu"));
        Run(h, v, 2);
        press({'M'});
        CHECK(config.menuKey == 'M');
        Click(h.Footer(kFooterUnbind));
        Run(h, v, 2);
        CHECK(config.menuKey == 0);
        Click(h.Footer(kFooterReset));
        Run(h, v, 2);
        CHECK(config.menuKey == DefaultBinding('V') && config.aheadKey == DefaultBinding('J') &&
              config.behindKey == DefaultBinding('K'));
        Click(row("Open rivals menu"));
        Run(h, v, 2);
        press({VK_F9});
        CHECK(config.menuKey == VK_F9);

        // Switching the mod off keeps its category available.
        step("Enabled", one);
        CHECK(!config.enabled && h.Open() && itemCount(tabs) == 4);
        step("Enabled", one);
        CHECK(config.enabled);
        h.keyDown = nullptr;
        step("Gauntlet", one);
        CHECK(!config.gauntlet);
        CHECK(commits == 0);
        ui.setSelected(tabs, 3);
        Run(h, v, 3);
        CHECK(h.Open() && commits == 1);
        CHECK(ui.visibility(h.Footer(kFooterUnbind)) == kVisibilityCollapsed);
        ui.setSelected(tabs, 2);
        Run(h, v, 3);
        step("Gauntlet", one);
        step("Gauntlet", one);
        commits = 0;
        h.Detach();
        CHECK(itemCount(footer) == 2);
        CHECK(commits == 1);
        const Config stored = LoadConfig(ini);
        CHECK(!stored.minimapMarkers && !stored.gauntlet && stored.completionDamage == 0 &&
              stored.startupNotice == StartupNotice::FailuresOnly && stored.menuKey == VK_F9);
        h.SetPages(pages);
    }

    View e(std::string("<Page ") + ns + R"(><Grid x:Name="Root"><TextBlock Text="x"/></Grid></Page>)");
    Run(h, e, 8);
    CHECK(h.Tried() && !h.Tab() && ChildCount(e.Find("Root")) == 1);
    h.Detach();

    // The built plugins provide their pages themselves.
    exported = nullptr;
    const std::filesystem::path rivalsDir = work / "plugins" / "RacingRivals";
    HMODULE rivalsMod = nullptr, otherMod = nullptr;
    auto startRivals = [&] {
        rivalsMod = LoadMod(rivalsPlugin, rivalsDir);
        CHECK(Export<BOOL(__stdcall*)()>(rivalsMod, "RacingRivals_TestStart")());
    };
    auto startOther = [&] {
        if (!otherPlugin.empty()) otherMod = LoadMod(otherPlugin, work / "plugins" / "OtherMod");
    };
    if (otherFirst) { startOther(); startRivals(); }
    else { startRivals(); startOther(); }

    std::filesystem::path exePath = dll.parent_path() / "Wreckfest2.exe";
    if (std::filesystem::exists(exePath)) {
        HMODULE exe = LoadLibraryExW(exePath.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
        CHECK(exe);
        if (exe) {
            const auto image = reinterpret_cast<std::uintptr_t>(exe);
            auto* table = reinterpret_cast<std::uintptr_t*>(image + 0x12C66D0);
            if (table[6] == image + 0x786B70 && table[7] == image + 0x78FE30) {
                MEMORY_BASIC_INFORMATION unhooked{}, hooked{};
                VirtualQuery(table, &unhooked, sizeof(unhooked));
                auto host = Export<BOOL(__stdcall*)(HMODULE, HMODULE, BOOL*)>(rivalsMod, "RacingRivals_TestHost");
                BOOL hosting = FALSE;
                auto otherHost = otherMod ? Export<BOOL(__stdcall*)(HMODULE, HMODULE)>(otherMod, "OtherMod_Host") : nullptr;
                if (otherFirst) {
                    CHECK(otherHost && otherHost(exe, noesis));
                    CHECK(host(exe, noesis, &hosting) && !hosting);
                } else {
                    CHECK(host(exe, noesis, &hosting) && hosting);
                    if (otherHost) {
                        CHECK(!otherHost(exe, noesis));
                        CHECK(Export<BOOL(__stdcall*)()>(otherMod, "OtherMod_HostAvailable")());
                    }
                }
                CHECK(table[6] != image + 0x786B70 && table[7] != image + 0x78FE30);
                CHECK(table[5] == image + 0x7867F0);
                VirtualQuery(table, &hooked, sizeof(hooked));
                CHECK(unhooked.Protect == hooked.Protect);
                CHECK(!StartGameHostFor(exe, noesis));
                // Any further mod can still tell that a compatible host is running.
                CHECK(GameHostAvailable());
                CHECK(!GameHostCapturingKey());
            } else {
                std::printf("Wreckfest2.exe is a different build; hook check skipped.\n");
            }
        }
    }

    auto found = DiscoverPages();
    CHECK(found.size() == (otherMod ? 2u : 1u));
    const Wf2SettingsPage* rivalsPage = nullptr;
    const Wf2SettingsPage* otherPage = nullptr;
    Host both(stand_ins);
    both.settleFrames = 2;
    both.SetPages(found);
    Run(both, v, 6);
    CHECK(both.TabCount() == found.size());
    for (std::size_t i = 0; i < found.size(); ++i) {
        CHECK(itemAt(tabs, static_cast<unsigned>(2 + i)).get() == both.Tab(i));
        const std::string title = ToString(ui.header(both.Tab(i)));
        if (std::string(found[i]->id) == "RacingRivals") {
            rivalsPage = found[i];
            CHECK(title == "RACING RIVALS");
        } else {
            otherPage = found[i];
            CHECK(title == "OTHER MOD");
        }
        ui.setSelected(tabs, static_cast<int>(2 + i));
        Run(both, v, 3);
        CHECK(both.Open() && ui.isVisible(both.Page(i)));
    }
    CHECK(rivalsPage != nullptr);
    CHECK((otherPage != nullptr) == (otherMod != nullptr));
    if (rivalsPage) {
        void* c = rivalsPage->context;
        const Wf2Setting* enabled = Setting(rivalsPage, "Enabled");
        CHECK(enabled == &rivalsPage->settings[0] && enabled->get(c) == 1);
        Setting(rivalsPage, "Manual rival limit")->set(c, 4);
        if (otherPage) {
            const Wf2Setting& other = *Setting(otherPage, "Open menu");
            for (uint32_t i = 0; i < rivalsPage->settingCount; ++i) {
                const Wf2Setting& s = rivalsPage->settings[i];
                if (s.kind == WF2_SETTING_BINDING) CHECK(s.minimum != other.minimum);
            }
        }
        both.Detach();
        for (const auto* p : found) if (p->commit) p->commit(p->context);
        CHECK(rivals::LoadConfig(rivalsDir / "RacingRivals.ini").manualLimit == 4);
    }
    both.Detach();
    Export<void(__stdcall*)()>(rivalsMod, "RacingRivals_TestStop")();

    for (const auto& l : logs) CHECK(l.find("UI error") == std::string::npos);

    std::printf("%d checks, %d failures\n", checks, failures);
    std::fflush(stdout);
    std::_Exit(failures ? 1 : 0);
}
