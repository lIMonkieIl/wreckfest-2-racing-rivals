#pragma once
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mod_settings_api.h"
#include "noesis.h"

namespace ms {

using LogFn = void (*)(const char*);
void SetLogger(LogFn fn);
void Log(const char* fmt, ...);

// Type names of the rows the host creates and looks for.
struct ControlSet {
    const char* button = "Wf2Menu.SettingsButton";
    const char* slider = "Wf2Menu.SettingsSlider";
    const char* stepper = "Wf2Menu.SettingsStepper";
    const char* scroller = "Wf2Menu.ScrollViewerEx";
    const char* footerStack = "Wf2Menu.MenuActionButtonStack";
    const char* footerButton = "Wf2Menu.MenuActionButton";
};

// Collects every page exported by modules loaded in this process.
std::vector<const Wf2SettingsPage*> DiscoverPages();
bool ValidPage(const Wf2SettingsPage* page);

// The game's own binding popup, when the host can open it safely.
struct NativePopup {
    // Creates a popup whose own input capture is switched off.
    std::function<Ref()> create;
    std::function<bool(Obj)> show;
    std::function<void(Obj)> close;
    std::function<bool(Obj)> closed;
};

enum FooterAction { kFooterSelect, kFooterUnbind, kFooterReset, kFooterCount };

// One attached Settings screen. Adds a category for each mod after the game's own categories.
class Host {
public:
    explicit Host(ControlSet controls = {});
    ~Host();

    void SetPages(std::vector<const Wf2SettingsPage*> pages);
    // Called each UI frame while the Settings screen is active.
    void Tick(Obj screen);
    // Releases everything. Commits page changes.
    void Detach();

    bool Attached() const { return static_cast<bool>(screen_); }
    bool Tried() const { return tried_; }
    bool Open() const { return open_ >= 0; }
    bool Capturing() const { return capture_ >= 0; }
    Obj Screen() const { return screen_.get(); }
    std::size_t TabCount() const { return categories_.size(); }
    Obj Tab(std::size_t i = 0) const { return i < categories_.size() ? categories_[i].tab.get() : nullptr; }
    Obj Page(std::size_t i = 0) const { return i < categories_.size() ? categories_[i].page.get() : nullptr; }
    std::size_t RowCount() const { return rows_.size(); }
    Obj RowAt(std::size_t i) const { return i < rows_.size() ? rows_[i].control.get() : nullptr; }
    Obj Footer(FooterAction a) const { return footer_[a].get(); }
    Obj Popup() const { return popup_.get(); }

    int settleFrames = 3;
    NativePopup nativePopup;
    std::function<bool(int)> keyDown; // Keyboard state. Tests replace it.

private:
    struct Pending { std::size_t index; int value; };
    struct Row {
        const Wf2SettingsPage* page;
        const Wf2Setting* setting;
        Ref control;
        float shown = 0;
        std::string text;
    };
    struct Preview {
        const Wf2SettingsPage* page;
        Ref text, bar, fill;
        std::string last;
        std::uint32_t color = 0;
    };
    struct Category {
        const Wf2SettingsPage* mod;
        std::string title;
        Ref tab, scroller, page;
        std::size_t firstRow = 0, endRow = 0;
        bool bindings = false;
    };

    Obj FindTabs(Obj screen);
    bool Attach(Obj screen);
    Ref MakeControl(const char* type, const std::string& attributes = {});
    Ref MakeHeading(const char* label);
    bool BuildPage(const Wf2SettingsPage* mod, Obj sampleList);
    void BuildFooter(Obj screen);
    void UpdateFooter();
    void FitTabs(Obj screen);
    void Sync();
    void Commit();
    void SetLabel(Obj control, const char* text);
    void RefreshRow(Row& row, bool force);
    Obj CancelCommand();
    Obj Command(std::function<void(Obj)> callback);
    void Queue(std::size_t index, Obj param);
    void Apply(const Pending& input);
    bool FocusInside(Obj root);
    bool KeyDown(int key) const;
    void StartCapture(std::size_t index);
    void PollCapture();
    void EndCapture();
    bool ShowFallbackPopup(const std::string& title);
    void FooterPressed(FooterAction action);
    int FocusedBinding() const;

    ControlSet controls_;
    std::vector<const Wf2SettingsPage*> pages_;
    Ref screen_, tabs_;
    std::vector<Category> categories_;
    std::vector<Ref> commands_;
    std::vector<Row> rows_;
    std::vector<Preview> previews_;
    std::vector<Pending> pending_;
    Ref footerStack_;
    std::array<Ref, kFooterCount> footer_;
    std::vector<FooterAction> footerPending_;
    Ref strip_, stripTransform_;
    Ref popup_, popupParent_;
    bool popupNative_ = false;
    int capture_ = -1;
    bool captureArmed_ = false;
    int captured_ = -1; // Binding taken, held until its keys are released.
    int captureFrames_ = 0;
    bool cancelRequested_ = false;
    Obj cancel_ = nullptr;
    int footerState_ = 0;
    int frames_ = 0;
    int focusFrames_ = 0;
    int fitFrames_ = 0;
    int open_ = -1;
    bool tried_ = false;
    bool dirty_ = false;
};

} // namespace ms
