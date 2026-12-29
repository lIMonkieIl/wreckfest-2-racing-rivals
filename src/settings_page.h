#pragma once
#include <functional>
#include <memory>

#include "core.h"
#include "mod_settings_api.h"

namespace rivals {

struct SettingsAccess {
    std::function<Config()> read;
    std::function<void(const Config&)> write;
    std::function<void()> commit;
};

// The RACING RIVALS category of the game's Settings screen.
class SettingsPage {
public:
    explicit SettingsPage(SettingsAccess access);
    ~SettingsPage();
    SettingsPage(const SettingsPage&) = delete;
    SettingsPage& operator=(const SettingsPage&) = delete;

    const Wf2SettingsPage* Page() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rivals
