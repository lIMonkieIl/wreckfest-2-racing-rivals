#include "host.h"

#include "mod_keys.h"

#include <psapi.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace ms {

namespace {
LogFn logger = nullptr;
void ErrorSink(const char* message) { Log("UI error: %s", message); }

const char* kXamlNs =
    R"(xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml")";

constexpr const char* kTabControlName = "SettingsTabControl";
constexpr const char* kPrompt = "Press a button or move an axis...";

bool Matches(Obj o, const char* type) {
    Type t = TypeOf(o);
    const char* n = t ? ui.typeName(t) : nullptr;
    return n && std::strcmp(n, type) == 0;
}

bool Named(Obj o, const char* name) {
    const char* n = ui.name(o);
    return n && std::strcmp(n, name) == 0;
}

int ItemCount(Obj items) { return ui.itemCount(static_cast<char*>(items) + 0x18); }

Obj ItemAt(Obj items, int index) {
    Obj item = nullptr;
    ui.itemAt(items, &item, static_cast<unsigned>(index));
    if (item) ui.release(item); // The collection keeps it alive.
    return item;
}

std::string Upper(const char* text) {
    std::string s = text ? text : "";
    for (char& c : s)
        if (static_cast<unsigned char>(c) < 0x80) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

Obj FindLogical(Obj root, const char* name) {
    Obj found = nullptr;
    WalkLogical(root, [&](Obj o, int) {
        if (found) return false;
        if (Named(o, name)) { found = o; return false; }
        return true;
    });
    return found;
}

// The first child of a tab's content that lays out rows vertically.
Obj FirstList(Obj content) {
    Obj found = nullptr;
    WalkLogical(content, [&](Obj o, int) {
        if (found) return false;
        if (Is(o, ui.stackPanel) && ui.orientation(o) == 1 && ChildCount(o) > 0) { found = o; return false; }
        return true;
    }, 6);
    return found;
}

bool ApplyStyle(Obj target, Obj style) {
    if (!Is(style, ui.styleType)) return false;
    Type want = ui.styleTarget(style);
    Type have = TypeOf(target);
    if (want && have != want && !ui.isDescendant(have, want)) return false;
    if (ui.style(target) != style) ui.setStyle(target, style);
    return true;
}

// Uses the game's own .NET-style number formats, such as F0.
std::string SliderFormat(float step) {
    int decimals = 0;
    float scaled = step;
    while (decimals < 3 && std::fabs(scaled - std::round(scaled)) > 0.001f) {
        scaled *= 10;
        ++decimals;
    }
    return "F" + std::to_string(decimals);
}

std::string Formatted(const Wf2Setting& s, void* context, float value) {
    char text[96] = {};
    s.format(context, value, text, sizeof(text));
    text[sizeof(text) - 1] = 0;
    return text;
}

const std::vector<int>& SupportedKeys() {
    static const std::vector<int> keys = [] {
        std::vector<int> out;
        for (int key = 0x08; key < 0xFF; ++key)
            if (!modkeys::KeyName(key).empty()) out.push_back(key);
        return out;
    }();
    return keys;
}

int Choice(const Wf2Setting& s, float value) {
    const int low = static_cast<int>(std::lround(s.minimum)), high = static_cast<int>(std::lround(s.maximum));
    return std::isfinite(value) ? std::clamp(static_cast<int>(std::lround(value)), low, high) : low;
}
} // namespace

void SetLogger(LogFn fn) { logger = fn; }

void Log(const char* fmt, ...) {
    if (!logger) return;
    char buffer[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    logger(buffer);
}

bool ValidPage(const Wf2SettingsPage* page) {
    if (!page || page->version != WF2_MOD_SETTINGS_VERSION ||
        page->size < sizeof(Wf2SettingsPage))
        return false;
    if (!page->id || !*page->id || !page->title || page->settingCount > 256) return false;
    if (page->settingCount && !page->settings) return false;
    for (std::uint32_t i = 0; i < page->settingCount; ++i) {
        const Wf2Setting& s = page->settings[i];
        if (!s.label) return false;
        if (s.kind == WF2_SETTING_HEADING) continue;
        if (s.kind == WF2_SETTING_ACTION) {
            if (!s.set) return false;
            continue;
        }
        if (!s.get || !s.set) return false;
        if (s.kind == WF2_SETTING_SLIDER) {
            if (!(s.maximum > s.minimum) || !(s.step > 0) || !std::isfinite(s.minimum) || !std::isfinite(s.maximum))
                return false;
        } else if (s.kind == WF2_SETTING_CHOICE) {
            if (!s.format || !std::isfinite(s.minimum) || !std::isfinite(s.maximum) || !(s.maximum > s.minimum) ||
                s.maximum - s.minimum > 10000)
                return false;
        } else if (s.kind == WF2_SETTING_BINDING) {
            if (!std::isfinite(s.minimum) || s.minimum < 0 || s.minimum > 0x7FF ||
                !modkeys::Valid(static_cast<int>(std::lround(s.minimum))))
                return false;
        } else if (s.kind != WF2_SETTING_TOGGLE) {
            return false;
        }
    }
    return true;
}

std::vector<const Wf2SettingsPage*> DiscoverPages() {
    std::vector<const Wf2SettingsPage*> pages;
    std::vector<HMODULE> modules(1024);
    DWORD needed = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &needed))
        return pages;
    modules.resize(std::min<std::size_t>(modules.size(), needed / sizeof(HMODULE)));
    for (HMODULE m : modules) {
        auto get = reinterpret_cast<Wf2ModSettingsGetPage>(GetProcAddress(m, WF2_MOD_SETTINGS_EXPORT));
        if (!get) continue;
        const Wf2SettingsPage* page = get(WF2_MOD_SETTINGS_VERSION);
        if (!page) continue;
        if (!ValidPage(page)) {
            Log("Skipped an incompatible Mod Settings page.");
            continue;
        }
        const bool duplicate = std::any_of(pages.begin(), pages.end(), [&](auto* p) { return std::strcmp(p->id, page->id) == 0; });
        if (!duplicate) pages.push_back(page);
    }
    return pages;
}

Host::Host(ControlSet controls) : controls_(controls) {}
Host::~Host() { Detach(); }
void Host::SetPages(std::vector<const Wf2SettingsPage*> pages) { pages_ = std::move(pages); }

// Controls keep the names their own XAML gives them. The game's controls bind
// to those names internally, so renaming one would break it.
Ref Host::MakeControl(const char* type, const std::string& attributes) {
    const std::string full = type;
    std::string xaml;
    const auto dot = full.rfind('.');
    if (dot == std::string::npos) {
        xaml = "<" + full + " " + kXamlNs + " " + attributes + "/>";
    } else {
        // Creating through XAML runs the same setup the game's own rows get.
        xaml = "<m:" + full.substr(dot + 1) + " " + kXamlNs + " xmlns:m=\"clr-namespace:" + full.substr(0, dot) + "\" " + attributes + "/>";
    }
    if (!ui.isRegistered(ui.addString(type))) {
        Log("Control %s is not registered.", type);
        return {};
    }
    Ref c = Parse(xaml);
    if (!c && attributes.empty()) c = Create(type);
    return c;
}

void Host::SetLabel(Obj control, const char* text) {
    const std::string label = Upper(text);
    if (!SetText(control, "LabelText", label.c_str()) && Is(control, ui.contentControl)) ui.setContentText(control, label.c_str());
}

Obj Host::Command(std::function<void(Obj)> callback) {
    Obj cmd = CreateCommand(std::move(callback));
    if (cmd) commands_.push_back(Ref::Adopt(cmd));
    return cmd;
}

void Host::Queue(std::size_t index, Obj param) {
    if (pending_.size() >= 32) return;
    Pending p{index, 0};
    if (param && TypeName(param) == "Boxed<Int32>") std::memcpy(&p.value, static_cast<char*>(param) + 0x18, sizeof(p.value));
    pending_.push_back(p);
}

void Host::Apply(const Pending& input) {
    if (input.index >= rows_.size()) return;
    Row& row = rows_[input.index];
    const Wf2Setting& s = *row.setting;
    void* context = row.page->context;
    if (s.kind == WF2_SETTING_BINDING) {
        StartCapture(input.index);
        return;
    }
    if (s.kind == WF2_SETTING_ACTION) {
        s.set(context, 1.0f);
    } else if (input.value == 0) {
        return;
    } else if (s.kind == WF2_SETTING_TOGGLE) {
        s.set(context, s.get(context) != 0 ? 0.0f : 1.0f);
    } else if (s.kind == WF2_SETTING_CHOICE) {
        const int low = static_cast<int>(std::lround(s.minimum)), high = static_cast<int>(std::lround(s.maximum));
        int next = Choice(s, s.get(context)) + (input.value < 0 ? -1 : 1);
        if (next > high) next = low;
        if (next < low) next = high;
        s.set(context, static_cast<float>(next));
    } else {
        return;
    }
    dirty_ = true;
}

Ref Host::MakeHeading(const char* label) {
    Ref b = MakeControl(controls_.button);
    if (!b || !Is(b.get(), ui.uiElement)) return {};
    SetLabel(b.get(), label);
    SetBool(b.get(), "IsTitle", true);
    // Matches the game's own section headings.
    ui.setFocusable(b.get(), false);
    ui.setEnabled(b.get(), false);
    ui.setHitTest(b.get(), false);
    return b;
}

Obj Host::FindTabs(Obj screen) {
    Obj named = nullptr, any = nullptr;
    auto visit = [&](Obj o, int) {
        if (named) return false;
        if (!Is(o, ui.tabControl)) return true;
        if (Named(o, kTabControlName)) named = o;
        else if (!any) any = o;
        return false;
    };
    WalkLogical(screen, visit);
    if (!named && !any) WalkVisual(screen, visit);
    return named ? named : any;
}

bool Host::Attach(Obj screen) {
    if (pages_.empty()) return false;
    Obj tabs = FindTabs(screen);
    Obj items = tabs ? ui.items(tabs) : nullptr;
    if (!items || ui.itemsReadOnly(items) || ItemCount(items) < 1) {
        Log("No Settings category bar was found. The Settings screen was left unchanged.");
        return false;
    }
    const int count = ItemCount(items);
    Obj first = ItemAt(items, 0);
    Obj last = ItemAt(items, count - 1);
    if (!Is(first, ui.tabItem) || !Is(last, ui.tabItem)) {
        Log("The Settings categories have an unexpected type. The Settings screen was left unchanged.");
        return false;
    }
    tabs_ = Ref::Retain(tabs);

    Obj sampleContent = ui.content(first);
    Obj sampleList = FirstList(sampleContent);
    Obj sampleScroller = Is(sampleContent, ui.scrollViewer) ? sampleContent : nullptr;
    if (!sampleScroller && sampleList) {
        for (Obj p = ui.parent(sampleList); p && p != first; p = ui.parent(p))
            if (Is(p, ui.scrollViewer)) { sampleScroller = p; break; }
    }

    Obj listStyle = ui.findResource(tabs, "PagePanel");
    const std::string after = ui.header(last) ? ToString(ui.header(last)) : std::string("the last category");
    Ref lastStyle = Ref::Retain(ui.style(last));
    for (const Wf2SettingsPage* mod : pages_) {
        Category cat{};
        cat.mod = mod;
        cat.title = Upper(*mod->title ? mod->title : mod->id);
        cat.firstRow = rows_.size();
        categories_.push_back(std::move(cat));
        Category& c = categories_.back();
        c.page = Parse(std::string("<StackPanel ") + kXamlNs + R"( x:Name="ModSettingsPage"/>)");
        if (!c.page) return false;
        if (!BuildPage(mod, sampleList)) return false;
        c.endRow = rows_.size();
        Obj page = c.page.get();
        if (!ApplyStyle(page, listStyle)) {
            if (!(sampleList && ApplyStyle(page, ui.style(sampleList)))) {
                const float w = sampleList ? (std::isnan(ui.width(sampleList)) ? ui.actualWidth(sampleList) : ui.width(sampleList)) : 0;
                ui.setWidth(page, w > 100 ? w : 900);
                ui.setHAlign(page, 0);
                ui.setVAlign(page, 0);
            }
        }
        c.scroller = ui.isRegistered(ui.addString(controls_.scroller)) ? MakeControl(controls_.scroller) : Ref();
        if (!c.scroller || !Is(c.scroller.get(), ui.scrollViewer)) c.scroller = Parse(std::string("<ScrollViewer ") + kXamlNs + "/>");
        c.tab = Parse(std::string("<TabItem ") + kXamlNs + R"( x:Name="ModSettingsTab"/>)");
        if (!c.scroller || !c.tab || !Is(c.tab.get(), ui.tabItem)) {
            Log("Could not create the %s category.", c.title.c_str());
            return false;
        }
        // No Tag: the game shows category-specific footer actions only for its own tags.
        ui.setHeaderText(c.tab.get(), c.title.c_str());
        ui.setContent(c.scroller.get(), page);
        ui.setContent(c.tab.get(), c.scroller.get());
        ApplyStyle(c.tab.get(), lastStyle.get());
        const int at = ItemCount(items);
        ui.addItem(items, c.tab.get());
        if (ItemCount(items) != at + 1 || ItemAt(items, at) != c.tab.get()) {
            Log("Could not add the %s category.", c.title.c_str());
            return false;
        }
        if (sampleScroller) {
            if (!ui.style(c.scroller.get())) ApplyStyle(c.scroller.get(), ui.style(sampleScroller));
            ui.setHAlign(c.scroller.get(), ui.hAlign(sampleScroller));
        }
        Log("Added the %s category.", c.title.c_str());
    }
    Log("Added %zu mod categor%s after %s.", categories_.size(), categories_.size() == 1 ? "y" : "ies", after.c_str());
    if (std::any_of(categories_.begin(), categories_.end(), [](const Category& c) { return c.bindings; })) BuildFooter(screen);
    fitFrames_ = 3;
    return true;
}

bool Host::BuildPage(const Wf2SettingsPage* mod, Obj sampleList) {
    Category& category = categories_.back();
    Ref page = category.page;

    Obj sliderSample = nullptr, stepperSample = nullptr;
    Obj search = sampleList ? sampleList : screen_.get();
    WalkLogical(search, [&](Obj o, int) {
        if (Matches(o, controls_.slider)) { if (!sliderSample) sliderSample = o; return false; }
        if (Matches(o, controls_.stepper)) { if (!stepperSample) stepperSample = o; return false; }
        return !(sliderSample && stepperSample);
    });
    auto adoptStyle = [](Obj control, Obj sample) {
        if (sample && !ui.style(control)) ApplyStyle(control, ui.style(sample));
    };

    // Borrow the game's font for the preview text.
    Obj fontSource = nullptr;
    if (Obj textParent = stepperSample ? stepperSample : sliderSample) {
        WalkVisual(textParent, [&](Obj o, int) {
            if (fontSource) return false;
            if (Is(o, ui.textBlock)) { fontSource = o; return false; }
            return true;
        }, 30);
    }

    for (std::uint32_t i = 0; i < mod->settingCount; ++i) {
        const Wf2Setting& s = mod->settings[i];
        if (s.kind == WF2_SETTING_HEADING) {
            if (Ref sub = MakeHeading(s.label)) AddChild(page.get(), sub.get());
            continue;
        }
        Row row{mod, &s, {}, 0, {}};
        const std::size_t index = rows_.size();
        if (s.kind == WF2_SETTING_ACTION || s.kind == WF2_SETTING_BINDING) {
            row.control = MakeControl(controls_.button);
            Obj c = row.control.get();
            if (!c || !Is(c, ui.baseButton)) { Log("Could not create a button."); return false; }
            SetLabel(c, s.label);
            Obj cmd = Command([this, index](Obj param) { Queue(index, param); });
            if (!cmd) return false;
            ui.setCommand(c, ICommandOf(cmd));
            if (s.kind == WF2_SETTING_BINDING) category.bindings = true;
        } else if (s.kind == WF2_SETTING_SLIDER) {
            row.control = MakeControl(controls_.slider);
            Obj c = row.control.get();
            if (!c || !Is(c, ui.slider)) { Log("Could not create a slider."); return false; }
            adoptStyle(c, sliderSample);
            SetLabel(c, s.label);
            SetText(c, "StringFormat", SliderFormat(s.step).c_str());
            ui.setTickPlacement(c, 0); // None
            ui.setMinimum(c, std::min(s.minimum, 0.0f));
            ui.setMaximum(c, s.maximum);
            ui.setMinimum(c, s.minimum);
            ui.setSmallChange(c, s.step);
            ui.setLargeChange(c, s.step);
            ui.setTick(c, s.step);
            ui.setSnap(c, true);
        } else {
            row.control = MakeControl(controls_.stepper);
            Obj c = row.control.get();
            if (!c) { Log("Could not create a toggle."); return false; }
            adoptStyle(c, stepperSample);
            SetLabel(c, s.label);
            Obj cmd = Command([this, index](Obj param) { Queue(index, param); });
            if (!cmd) return false;
            if (!SetObject(c, "StepperChangedCommand", cmd)) {
                if (Is(c, ui.baseButton)) ui.setCommand(c, ICommandOf(cmd));
                else { Log("The toggle control has no StepperChangedCommand."); return false; }
            }
        }
        AddChild(page.get(), row.control.get());
        RefreshRow(row, true);
        rows_.push_back(std::move(row));
    }
        if (mod->preview) {
            Ref box = Parse(std::string("<StackPanel ") + kXamlNs + R"x( Margin="18,14,18,18" IsHitTestVisible="False">
  <TextBlock x:Name="ModPreviewText" Foreground="LightGray" FontSize="18" TextWrapping="Wrap" Margin="0,0,0,8"/>
  <Border Background="#40FFFFFF" Height="20" HorizontalAlignment="Stretch">
    <Border x:Name="ModPreviewBar" HorizontalAlignment="Left" Width="10">
      <Border.Background><SolidColorBrush Color="White"/></Border.Background>
    </Border>
  </Border>
</StackPanel>)x");
            if (!box) return false;
            Preview pv{mod, {}, {}, {}, {}, 0};
            pv.text = Ref::Retain(FindLogical(box.get(), "ModPreviewText"));
            pv.bar = Ref::Retain(FindLogical(box.get(), "ModPreviewBar"));
            pv.fill = GetObject(pv.bar.get(), FindProp(pv.bar.get(), "Background"));
            if (!pv.text || !pv.bar || !pv.fill) return false;
            if (fontSource && ui.fontFamily(fontSource)) {
                ui.setFontFamily(pv.text.get(), ui.fontFamily(fontSource));
                const float size = ui.fontSize(fontSource);
                if (size >= 10 && size <= 40) ui.setFontSize(pv.text.get(), size);
            }
            AddChild(page.get(), box.get());
            previews_.push_back(std::move(pv));
        }
    return true;
}

void Host::BuildFooter(Obj screen) {
    Obj stack = nullptr;
    WalkLogical(screen, [&](Obj o, int) {
        if (stack) return false;
        if (Matches(o, controls_.footerStack) && Is(o, ui.itemsControl)) { stack = o; return false; }
        return true;
    });
    Obj items = stack ? ui.items(stack) : nullptr;
    if (!items || ui.itemsReadOnly(items)) {
        Log("The Settings footer was not found. Unbind and reset actions are unavailable.");
        return;
    }
    struct Spec { const char* text; const char* trigger; };
    const Spec specs[kFooterCount] = {{"SELECT", "Accept"}, {"UNBIND", "Context2"}, {"RESET TO DEFAULTS", "Context1"}};
    const bool native = std::string(controls_.footerButton).find('.') != std::string::npos;
    int back = -1;
    for (int i = 0; i < ItemCount(items); ++i) {
        Obj item = ItemAt(items, i);
        if (GetText(item, native ? "ButtonText" : "Content") == "BACK") { back = i; break; }
    }
    if (back < 0) {
        Log("The Settings footer has an unexpected layout.");
        return;
    }
    for (int a = 0; a < kFooterCount; ++a) {
        const Spec& spec = specs[a];
        std::string attributes = "IsEnabled=\"False\" Visibility=\"Collapsed\" ";
        if (native) {
            attributes += std::string("ButtonText=\"") + spec.text + "\" TriggerButton=\"" + spec.trigger + "\"";
            if (a == kFooterSelect) attributes += " ForwardTriggerInput=\"True\"";
        } else {
            attributes += std::string("Content=\"") + spec.text + "\" Focusable=\"False\"";
        }
        Ref button = MakeControl(controls_.footerButton, attributes);
        if (!button || !Is(button.get(), ui.uiElement)) {
            Log("Could not create the %s footer action.", spec.text);
            for (Ref& f : footer_) f.reset();
            return;
        }
        const auto action = static_cast<FooterAction>(a);
        if (!native || a != kFooterSelect) {
            Obj cmd = Command([this, action](Obj) {
                if (footerPending_.size() < 8) footerPending_.push_back(action);
            });
            if (!cmd) {
                for (Ref& f : footer_) f.reset();
                return;
            }
            if (native) {
                if (!SetObject(button.get(), "ButtonCommand", cmd)) {
                    Log("The footer action has no ButtonCommand.");
                    for (Ref& f : footer_) f.reset();
                    return;
                }
            } else if (Is(button.get(), ui.baseButton)) {
                ui.setCommand(button.get(), ICommandOf(cmd));
            }
        }
        if (!ui.style(button.get())) ApplyStyle(button.get(), ui.style(ItemAt(items, back)));
        footer_[a] = button;
    }
    footerStack_ = Ref::Retain(stack);
    footerState_ = 0;
    ui.insertItem(items, static_cast<unsigned>(back + 1), footer_[kFooterUnbind].get());
    ui.insertItem(items, static_cast<unsigned>(back + 2), footer_[kFooterReset].get());
    ui.insertItem(items, static_cast<unsigned>(back), footer_[kFooterSelect].get());
}

void Host::UpdateFooter() {
    if (!footerStack_) return;
    const bool show = open_ >= 0 && categories_[open_].bindings;
    // During capture the footer stays in place but cannot act.
    const int state = !show ? 0 : Capturing() ? 1 : 2;
    if (state == footerState_) return;
    footerState_ = state;
    for (Ref& f : footer_) {
        ui.setEnabled(f.get(), state == 2);
        ui.setVisibility(f.get(), show ? kVisibilityVisible : kVisibilityCollapsed);
    }
}

int Host::FocusedBinding() const {
    if (open_ < 0) return -1;
    const Category& c = categories_[open_];
    for (std::size_t i = c.firstRow; i < c.endRow; ++i)
        if (rows_[i].setting->kind == WF2_SETTING_BINDING && ui.focusWithin(rows_[i].control.get()))
            return static_cast<int>(i);
    return -1;
}

void Host::FooterPressed(FooterAction action) {
    if (open_ < 0 || Capturing()) return;
    const Category& c = categories_[open_];
    if (!c.bindings) return;
    if (action == kFooterUnbind) {
        const int i = FocusedBinding();
        if (i < 0) return;
        rows_[i].setting->set(rows_[i].page->context, 0.0f);
        dirty_ = true;
    } else if (action == kFooterReset) {
        for (std::size_t i = c.firstRow; i < c.endRow; ++i)
            if (rows_[i].setting->kind == WF2_SETTING_BINDING) rows_[i].setting->set(rows_[i].page->context, 0.0f);
        for (std::size_t i = c.firstRow; i < c.endRow; ++i)
            if (rows_[i].setting->kind == WF2_SETTING_BINDING)
                rows_[i].setting->set(rows_[i].page->context, rows_[i].setting->minimum);
        dirty_ = true;
    } else if (action == kFooterSelect) {
        Obj kb = ui.keyboard(screen_.get());
        Obj focused = kb ? ui.focused(kb) : nullptr;
        for (std::size_t i = c.firstRow; focused && i < c.endRow; ++i) {
            Obj control = rows_[i].control.get();
            if (!ui.focusWithin(control)) continue;
            const auto kind = rows_[i].setting->kind;
            if (kind == WF2_SETTING_BINDING || kind == WF2_SETTING_ACTION) Apply({i, 0});
            break;
        }
    }
}

// Shrinks the category bar if many mods would push it past the edge of the screen.
void Host::FitTabs(Obj screen) {
    if (categories_.empty()) return;
    Obj strip = ui.visualParent(categories_.front().tab.get());
    if (!Is(strip, ui.panel) || !ui.isItemsHost(strip)) return;
    const float available = ui.actualWidth(tabs_.get()) - 120; // Room for the Q and E hints.
    const float wanted = ui.desiredSize(strip)->x;
    if (!(available > 200) || !(wanted > 0)) return;
    Log("Settings category bar uses %.0f of %.0f.", wanted, available);
    if (wanted <= available) return;
    strip_ = Ref::Retain(strip);
    stripTransform_ = Ref::Retain(ui.layoutTransform(strip));
    char text[160];
    std::snprintf(text, sizeof(text), "<ScaleTransform ScaleX=\"%.3f\" ScaleY=\"%.3f\" ", available / wanted, available / wanted);
    Ref transform = Parse(std::string(text) + kXamlNs + "/>");
    if (transform) ui.setLayoutTransform(strip, transform.get());
    (void)screen;
}

bool Host::KeyDown(int key) const {
    if (keyDown) return keyDown(key);
    return (GetAsyncKeyState(key) & 0x8000) != 0;
}

bool Host::ShowFallbackPopup(const std::string& title) {
    Obj root = Is(screen_.get(), ui.contentControl) ? ui.content(screen_.get()) : nullptr;
    if (!Is(root, ui.grid)) {
        // Find the nearest grid outside the category bar.
        for (Obj p = ui.parent(tabs_.get()); p; p = ui.parent(p))
            if (Is(p, ui.grid)) root = p;
    }
    if (!Is(root, ui.grid)) return false;
    Ref popup = Parse(std::string("<Border ") + kXamlNs + R"x( x:Name="ModBindingPopup" Width="640" Height="360"
        CornerRadius="16" Background="#F51A1A1A" HorizontalAlignment="Center" VerticalAlignment="Center" Panel.ZIndex="1000">
      <Grid>
        <StackPanel VerticalAlignment="Center" HorizontalAlignment="Center">
          <TextBlock x:Name="ModBindingTitle" Foreground="#FF8A8A8A" FontSize="30" HorizontalAlignment="Center" Margin="0,0,0,14"/>
          <TextBlock x:Name="ModBindingPrompt" Foreground="White" FontSize="26" HorizontalAlignment="Center"/>
        </StackPanel>
        <Button x:Name="ModBindingCancel" Content="Esc  CANCEL" Foreground="White" Background="#FF262626" BorderThickness="0"
                Padding="12,6" FontSize="18" HorizontalAlignment="Left" VerticalAlignment="Bottom" Margin="24" Focusable="False"/>
      </Grid>
    </Border>)x");
    if (!popup) return false;
    ui.setText(FindLogical(popup.get(), "ModBindingTitle"), title.c_str());
    ui.setText(FindLogical(popup.get(), "ModBindingPrompt"), kPrompt);
    Obj cmd = CancelCommand();
    if (cmd) ui.setCommand(FindLogical(popup.get(), "ModBindingCancel"), ICommandOf(cmd));
    ui.setRowSpan(popup.get(), 1000);
    ui.setColumnSpan(popup.get(), 1000);
    AddChild(root, popup.get());
    popup_ = popup;
    popupParent_ = Ref::Retain(root);
    popupNative_ = false;
    return true;
}

Obj Host::CancelCommand() {
    if (!cancel_) cancel_ = Command([this](Obj) { if (Capturing()) cancelRequested_ = true; });
    return cancel_;
}

void Host::StartCapture(std::size_t index) {
    if (Capturing() || index >= rows_.size() || open_ < 0) return;
    const std::string title = rows_[index].setting->label;
    popup_.reset();
    if (nativePopup.create && nativePopup.show && nativePopup.close && nativePopup.closed) {
        Ref popup = nativePopup.create();
        if (popup) {
            Obj p = popup.get();
            Obj cancel = CancelCommand();
            if (cancel && SetObject(p, "CancelCommand", cancel) && SetText(p, "HeaderText", title.c_str()) &&
                SetText(p, "BindingPrompt", kPrompt) && nativePopup.show(p)) {
                popup_ = popup;
                popupNative_ = true;
            }
        }
        if (!popup_) Log("The game's binding popup was unavailable; using a plain one.");
    }
    if (!popup_ && !ShowFallbackPopup(title)) {
        Log("Could not show the binding popup.");
        return;
    }
    capture_ = static_cast<int>(index);
    captureArmed_ = false;
    captured_ = -1;
    captureFrames_ = 0;
    cancelRequested_ = false;
}

void Host::PollCapture() {
    if (!Capturing()) return;
    ++captureFrames_;
    if (popupNative_ && nativePopup.closed(popup_.get())) {
        EndCapture();
        return;
    }
    if (popupNative_ && captureFrames_ > 90 && !ui.connected(popup_.get())) {
        nativePopup.close(popup_.get());
        popup_.reset();
        Log("The game's binding popup did not appear; using a plain one.");
        if (!ShowFallbackPopup(rows_[capture_].setting->label)) {
            EndCapture();
            return;
        }
    }
    if (!keyDown) {
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        if (pid != GetCurrentProcessId()) return;
    }
    int pressed = 0;
    for (int key : SupportedKeys())
        if (KeyDown(key)) { pressed = key; break; }
    const bool escape = KeyDown(VK_ESCAPE);
    if (cancelRequested_) captured_ = 0;
    if (captured_ >= 0) {
        // Keep the popup up until the keys are released, so they do not also reach the menu.
        if (pressed || escape) return;
        if (captured_ > 0) {
            Row& row = rows_[capture_];
            row.setting->set(row.page->context, static_cast<float>(captured_));
            dirty_ = true;
        }
        EndCapture();
        return;
    }
    if (!captureArmed_) {
        captureArmed_ = !pressed && !escape;
        return;
    }
    if (escape) {
        captured_ = 0;
    } else if (pressed) {
        int binding = pressed;
        if (KeyDown(VK_CONTROL)) binding |= modkeys::kCtrl;
        if (KeyDown(VK_SHIFT)) binding |= modkeys::kShift;
        if (KeyDown(VK_MENU)) binding |= modkeys::kAlt;
        captured_ = binding;
    }
}

void Host::EndCapture() {
    const int index = capture_;
    if (popup_) {
        if (popupNative_) nativePopup.close(popup_.get());
        else if (popupParent_) RemoveChild(popupParent_.get(), popup_.get());
    }
    const bool native = popupNative_;
    popup_.reset();
    popupParent_.reset();
    popupNative_ = false;
    capture_ = -1;
    captured_ = -1;
    cancelRequested_ = false;
    if (!native && index >= 0 && static_cast<std::size_t>(index) < rows_.size() && open_ >= 0)
        FocusInside(rows_[index].control.get());
}

void Host::RefreshRow(Row& row, bool force) {
    const Wf2Setting& s = *row.setting;
    if (s.kind == WF2_SETTING_BINDING) {
        const float v = s.get(row.page->context);
        row.shown = v;
        const int binding = std::isfinite(v) && v >= 0 && v <= 0x7FF ? static_cast<int>(std::lround(v)) : 0;
        std::string text = Upper(modkeys::Name(binding).c_str());
        if (text.empty()) text = "NONE";
        if (force || row.text != text) {
            row.text = text;
            SetText(row.control.get(), "ContentText", text.c_str());
        }
        return;
    }
    if (s.kind == WF2_SETTING_ACTION || s.kind == WF2_SETTING_CHOICE) {
        void* context = row.page->context;
        float v = s.get ? s.get(context) : 0.0f;
        if (s.kind == WF2_SETTING_CHOICE) v = static_cast<float>(Choice(s, v));
        row.shown = v;
        const std::string text = s.format ? Formatted(s, context, v) : s.onText ? s.onText : "";
        if (force || row.text != text) {
            row.text = text;
            SetText(row.control.get(), "ContentText", text.c_str());
        }
        return;
    }
    float v = s.get(row.page->context);
    Obj c = row.control.get();
    if (s.kind == WF2_SETTING_SLIDER) {
        v = std::clamp(std::isfinite(v) ? v : s.minimum, s.minimum, s.maximum);
        if (force || std::fabs(ui.value(c) - v) > s.step * 0.01f) ui.setValue(c, v);
        row.shown = ui.value(c);
        if (!s.format) return;
        char text[96] = {};
        s.format(row.page->context, row.shown, text, sizeof(text));
        if (force || row.text != text) {
            row.text = text;
            SetText(c, "DisplayText", text);
        }
    } else {
        const bool on = v != 0;
        row.shown = on ? 1.0f : 0.0f;
        const char* text = on ? (s.onText ? s.onText : "On") : (s.offText ? s.offText : "Off");
        if (force || row.text != text) {
            row.text = text;
            SetText(c, "ContentText", text);
        }
    }
}

void Host::Sync() {
    for (Row& row : rows_) {
        if (row.setting->kind == WF2_SETTING_SLIDER) {
            const float v = ui.value(row.control.get());
            if (std::isfinite(v) && std::fabs(v - row.shown) > row.setting->step * 0.01f) {
                row.setting->set(row.page->context, v);
                dirty_ = true;
            }
        }
        RefreshRow(row, false);
    }
    for (Preview& p : previews_) {
        char text[256] = {};
        float fill = 0;
        std::uint32_t argb = 0xFFFFFFFF;
        p.page->preview(p.page->context, text, sizeof(text), &fill, &argb);
        if (p.last != text) {
            p.last = text;
            ui.setText(p.text.get(), Upper(text).c_str());
        }
        Obj track = ui.parent(p.bar.get());
        float w = track ? ui.actualWidth(track) : 0;
        if (!(w > 1)) w = 600;
        if (!std::isfinite(fill)) fill = 0;
        const float target = std::max(4.0f, w * std::clamp(fill, 0.0f, 1.0f));
        if (!(std::fabs(ui.width(p.bar.get()) - target) < 0.5f)) ui.setWidth(p.bar.get(), target);
        if (p.color != argb) {
            p.color = argb;
            Color col{((argb >> 16) & 0xFF) / 255.0f, ((argb >> 8) & 0xFF) / 255.0f, (argb & 0xFF) / 255.0f,
                      ((argb >> 24) & 0xFF) / 255.0f};
            ui.setColor(p.fill.get(), &col);
        }
    }
}

void Host::Commit() {
    if (!dirty_) return;
    dirty_ = false;
    for (auto* p : pages_)
        if (p->commit) p->commit(p->context);
}

bool Host::FocusInside(Obj root) {
    Obj kb = ui.keyboard(root);
    if (!kb) return false;
    bool done = false;
    WalkVisual(root, [&](Obj o, int) {
        if (done) return false;
        if (Is(o, ui.uiElement) && ui.isFocusable(kb, o) && ui.focus(o)) { done = true; return false; }
        return true;
    }, 40);
    return done;
}

void Host::Tick(Obj screen) {
    if (!screen) return;
    if (screen != screen_.get()) {
        if (screen_) Detach();
        ui.LoadTypes();
        screen_ = Ref::Retain(screen);
        frames_ = 0;
        tried_ = false;
    }
    ErrorGuard guard(&ErrorSink);
    if (!ui.connected(screen_.get()) || !(ui.actualHeight(screen_.get()) > 0)) {
        if (!tried_) return;
    } else if (frames_ < 1000000) {
        ++frames_;
    }
    if (!tried_) {
        if (frames_ < settleFrames) return;
        tried_ = true;
        if (!Attach(screen_.get())) {
            // Clean up partial work but remember this screen so it is not retried every frame.
            Ref keep = screen_;
            const int frames = frames_;
            Detach();
            screen_ = keep;
            frames_ = frames;
            tried_ = true;
        }
        return;
    }
    if (categories_.empty()) return;
    if (fitFrames_ > 0 && --fitFrames_ == 0) FitTabs(screen_.get());

    int selected = -1;
    Obj item = ui.selectedItem(tabs_.get());
    for (std::size_t i = 0; i < categories_.size(); ++i)
        if (categories_[i].tab.get() == item) selected = static_cast<int>(i);

    auto actions = std::move(pending_);
    pending_.clear();
    auto footerActions = std::move(footerPending_);
    footerPending_.clear();
    if (open_ >= 0 && !Capturing()) {
        for (const Pending& a : actions) {
            const Category& c = categories_[open_];
            if (a.index >= c.firstRow && a.index < c.endRow) Apply(a);
        }
        for (FooterAction a : footerActions) FooterPressed(a);
    }

    if (open_ >= 0 && selected != open_) {
        EndCapture();
        Sync();
        const std::string left = categories_[open_].title;
        open_ = -1;
        focusFrames_ = 0;
        Commit();
        Log("Left the %s category.", left.c_str());
    }
    if (selected >= 0 && open_ < 0) {
        open_ = selected;
        Log("Opened the %s category.", categories_[open_].title.c_str());
        Sync();
        ui.scrollTop(categories_[open_].scroller.get());
        focusFrames_ = 15;
    }
    PollCapture();
    UpdateFooter();
    if (open_ < 0) return;
    Sync();
    if (focusFrames_ > 0) {
        --focusFrames_;
        const Category& c = categories_[open_];
        Obj target = c.firstRow < c.endRow ? rows_[c.firstRow].control.get() : nullptr;
        if (!target) {
            focusFrames_ = 0;
        } else if (ui.isVisible(target) && ui.actualHeight(target) > 0 && FocusInside(target)) {
            ui.bringIntoView(target);
            focusFrames_ = 0;
        }
    }
}

void Host::Detach() {
    if (!screen_) return;
    ErrorGuard guard(&ErrorSink);
    if (open_ >= 0 && !pending_.empty() && !Capturing()) {
        for (const Pending& a : pending_) Apply(a);
    }
    if (open_ >= 0) Sync();
    open_ = -1;
    EndCapture();
    for (Ref& c : commands_) DisableCommand(c.get());
    if (footerStack_) {
        if (Obj items = ui.items(footerStack_.get()))
            for (Ref& f : footer_)
                if (f) ui.removeItem(items, f.get());
    }
    for (Ref& f : footer_) f.reset();
    footerStack_.reset();
    footerPending_.clear();
    if (strip_) ui.setLayoutTransform(strip_.get(), stripTransform_.get());
    strip_.reset();
    stripTransform_.reset();
    if (tabs_) {
        if (Obj items = ui.items(tabs_.get()))
            for (Category& c : categories_)
                if (c.tab) ui.removeItem(items, c.tab.get());
    }
    categories_.clear();
    rows_.clear();
    previews_.clear();
    pending_.clear();
    commands_.clear();
    cancel_ = nullptr;
    footerState_ = 0;
    tabs_.reset();
    screen_.reset();
    tried_ = false;
    frames_ = focusFrames_ = fitFrames_ = 0;
    Commit();
}

} // namespace ms
