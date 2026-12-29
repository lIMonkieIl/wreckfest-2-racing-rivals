#include "settings_page.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "platform.h"

namespace rivals {
namespace {

constexpr std::size_t kMaxRows = 48;

int Config::* const kKeys[] = {&Config::menuKey, &Config::panelKey, &Config::automaticKey,
                               &Config::aheadKey, &Config::behindKey, &Config::summaryKey};

struct Row {
    Wf2Setting setting{};
    std::function<float(const Config&)> get;
    std::function<void(Config&, float)> set;
    std::function<std::string(float)> text;
};

} // namespace

struct SettingsPage::Impl {
    SettingsAccess access;
    std::vector<Row> rows;
    std::vector<Wf2Setting> settings;
    Wf2SettingsPage page{};

    template <std::size_t I> static float Get(void* context) {
        auto& self = *static_cast<Impl*>(context);
        return self.rows[I].get(self.access.read());
    }
    template <std::size_t I> static void Set(void* context, float value) {
        auto& self = *static_cast<Impl*>(context);
        if (!std::isfinite(value)) return;
        Config c = self.access.read();
        self.rows[I].set(c, value);
        Normalize(c);
        self.access.write(c);
    }
    template <std::size_t I> static void Format(void* context, float value, char* out, uint32_t size) {
        auto& self = *static_cast<Impl*>(context);
        if (out && size) std::snprintf(out, size, "%s", self.rows[I].text(value).c_str());
    }
    struct Callbacks {
        float (*get)(void*);
        void (*set)(void*, float);
        void (*format)(void*, float, char*, uint32_t);
    };
    template <std::size_t... I> static std::array<Callbacks, sizeof...(I)> Make(std::index_sequence<I...>) {
        return {{{&Get<I>, &Set<I>, &Format<I>}...}};
    }

    Row& Add(Wf2SettingKind kind, const char* label) {
        Row row;
        row.setting.kind = kind;
        row.setting.label = label;
        rows.push_back(std::move(row));
        return rows.back();
    }
    void Heading(const char* label) { Add(WF2_SETTING_HEADING, label); }
    void Toggle(const char* label, bool Config::* field) {
        auto& r = Add(WF2_SETTING_TOGGLE, label);
        r.setting.maximum = 1;
        r.setting.step = 1;
        r.setting.offText = "No";
        r.setting.onText = "Yes";
        r.get = [field](const Config& c) { return c.*field ? 1.0f : 0.0f; };
        r.set = [field](Config& c, float v) { c.*field = v != 0; };
    }
    Row& Integer(const char* label, int Config::* field, int low, int high, int step = 1) {
        auto& r = Add(WF2_SETTING_SLIDER, label);
        r.setting.minimum = static_cast<float>(low);
        r.setting.maximum = static_cast<float>(high);
        r.setting.step = static_cast<float>(step);
        r.get = [field](const Config& c) { return static_cast<float>(c.*field); };
        r.set = [field](Config& c, float v) { c.*field = static_cast<int>(std::lround(v)); };
        r.text = [](float v) { return std::to_string(std::lround(v)); };
        return r;
    }
    void Percent(const char* label, float Config::* field, float low, float high) {
        auto& r = Add(WF2_SETTING_SLIDER, label);
        r.setting.minimum = low * 100;
        r.setting.maximum = high * 100;
        r.setting.step = 1;
        r.get = [field](const Config& c) { return c.*field * 100; };
        r.set = [field](Config& c, float v) { c.*field = std::round(v) / 100; };
        r.text = [](float v) { return std::to_string(std::lround(v)) + "%"; };
    }
    template <class E> void Choice(const char* label, E Config::* field, std::vector<const char*> names) {
        auto& r = Add(WF2_SETTING_CHOICE, label);
        const int last = static_cast<int>(names.size()) - 1;
        r.setting.maximum = static_cast<float>(last);
        r.setting.step = 1;
        r.get = [field](const Config& c) { return static_cast<float>(static_cast<int>(c.*field)); };
        r.set = [field, last](Config& c, float v) {
            c.*field = static_cast<E>(std::clamp(static_cast<int>(std::lround(v)), 0, last));
        };
        r.text = [names, last](float v) {
            return std::string(names[std::clamp(static_cast<int>(std::lround(v)), 0, last)]);
        };
    }
    void Key(const char* label, int Config::* field) {
        auto& r = Add(WF2_SETTING_BINDING, label);
        r.setting.minimum = static_cast<float>(Config{}.*field);
        r.get = [field](const Config& c) { return static_cast<float>(c.*field); };
        r.set = [field](Config& c, float v) {
            const int binding = static_cast<int>(std::lround(v));
            if (!modkeys::Valid(binding)) return;
            // One shortcut triggers only one Racing Rivals action.
            for (auto other : kKeys)
                if (other != field && binding && c.*other == binding) c.*other = 0;
            c.*field = binding;
        };
    }

    void Build();
};

void SettingsPage::Impl::Build() {
    rows.reserve(kMaxRows);
    Toggle("Enabled", &Config::enabled);
    Heading("Rivals");
    Integer("Manual rival limit", &Config::manualLimit, 0, kMaxRivals);
    Toggle("Automatic rivals", &Config::enableAutomatic);
    Integer("Automatic rival limit", &Config::automaticLimit, 0, kMaxRivals);
    Choice("Choose rivals from", &Config::autoSource, {"Drivers who hit me", "Drivers I hit", "Both"});
    Integer("Minimum hits", &Config::minimumHits, 1, 20);
    Integer("Replacement delay", &Config::holdSeconds, 0, 120).text = [](float v) {
        return std::to_string(std::lround(v)) + " S";
    };
    Integer("Completion damage", &Config::completionDamage, 0, 100).text = [](float v) {
        const long n = std::lround(v);
        return n == 0 ? std::string("Off") : std::to_string(n) + "%";
    };
    Toggle("Ignore teammates", &Config::ignoreTeammates);
    Toggle("Enable online", &Config::enableOnline);

    Heading("Display");
    Toggle("Game rival markers", &Config::nativeMarkers);
    Toggle("Minimap rival markers", &Config::minimapMarkers);
    Toggle("Rival panel", &Config::showPanel);
    Toggle("Popups", &Config::showPopups);
    Toggle("End of race results", &Config::showSummary);
    Choice("Startup mod notice", &Config::startupNotice, {"Always", "Failures only", "Off"});
    Percent("Panel horizontal", &Config::panelX, 0, 0.95f);
    Percent("Panel vertical", &Config::panelY, 0, 0.95f);
    Percent("Size", &Config::scale, 0.6f, 2.0f);
    auto& reset = Add(WF2_SETTING_ACTION, "Panel position");
    reset.setting.onText = "Reset";
    reset.set = [](Config& c, float) {
        const Config defaults;
        c.panelX = defaults.panelX;
        c.panelY = defaults.panelY;
    };

    Heading("Racing modes");
    Toggle("Banger race", &Config::banger);
    Toggle("Folk race", &Config::folk);
    Toggle("Suicide race", &Config::suicide);
    Toggle("Waypoint race", &Config::waypoint);
    Toggle("Gauntlet", &Config::gauntlet);
    Toggle("Time trial", &Config::timeTrial);

    Heading("Controls");
    Key("Open rivals menu", &Config::menuKey);
    Key("Toggle rival panel", &Config::panelKey);
    Key("Toggle automatic rivals", &Config::automaticKey);
    Key("Add driver ahead", &Config::aheadKey);
    Key("Add driver behind", &Config::behindKey);
    Key("Toggle results", &Config::summaryKey);

    static const auto callbacks = Make(std::make_index_sequence<kMaxRows>{});
    for (std::size_t i = 0; i < rows.size(); ++i) {
        Wf2Setting s = rows[i].setting;
        if (rows[i].get) s.get = callbacks.at(i).get;
        if (rows[i].set) s.set = callbacks.at(i).set;
        if (rows[i].text) s.format = callbacks.at(i).format;
        settings.push_back(s);
    }
    page.version = WF2_MOD_SETTINGS_VERSION;
    page.size = sizeof(Wf2SettingsPage);
    page.id = "RacingRivals";
    page.title = "Racing Rivals";
    page.context = this;
    page.settingCount = static_cast<uint32_t>(settings.size());
    page.settings = settings.data();
    page.commit = [](void* context) { static_cast<Impl*>(context)->access.commit(); };
}

SettingsPage::SettingsPage(SettingsAccess access) : impl_(std::make_unique<Impl>()) {
    impl_->access = std::move(access);
    impl_->Build();
}
SettingsPage::~SettingsPage() = default;
const Wf2SettingsPage* SettingsPage::Page() const { return &impl_->page; }

} // namespace rivals
