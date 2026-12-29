#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <string>
#include <vector>

#include "mod_keys.h"

namespace rivals {

constexpr int kDrivers = 24;
constexpr int kMaxRivals = 5;

// A key binding: a virtual key code plus modifier flags. Zero is unbound.
constexpr int DefaultBinding(int key) { return key | modkeys::kCtrl | modkeys::kShift; }

enum class AutoSource { Received, Dealt, Combined };
enum class StartupNotice { Always, FailuresOnly, Off };

struct Config {
    bool enabled = true;
    bool enableOnline = true;
    bool enableAutomatic = true;
    int manualLimit = 2;
    int automaticLimit = 1;
    AutoSource autoSource = AutoSource::Received;
    int minimumHits = 1;
    int holdSeconds = 10;
    bool ignoreTeammates = true;
    int completionDamage = 20; // Damage target in percent for completion and failure. Zero disables both.
    bool nativeMarkers = true;
    bool minimapMarkers = true;
    bool showPanel = true;
    bool showPopups = true;
    bool showSummary = true;
    StartupNotice startupNotice = StartupNotice::Always;
    float panelX = 0.02f;
    float panelY = 0.30f;
    float scale = 1.0f;
    int menuKey = DefaultBinding('V');
    int panelKey = DefaultBinding('B');
    int automaticKey = DefaultBinding('G');
    int aheadKey = DefaultBinding('J');
    int behindKey = DefaultBinding('K');
    int summaryKey = DefaultBinding('P');
    bool banger = true, suicide = true, waypoint = true, gauntlet = true, folk = true, timeTrial = true;
};

enum class Status { Unknown, Racing, Finished, Wrecked, Out };

struct Driver {
    bool present = false;
    std::string name;
    int team = 255;
    int position = 0; // One-based; zero means unknown.
    Status status = Status::Unknown;
    float health = -1;
    float distance = -1;
    bool visible = true; // In the camera view. Used only for the markers above cars.
};

struct Snapshot {
    bool active = false;
    bool replay = false;
    bool hidden = false;
    bool online = false;
    bool limited = false;
    bool teams = false;
    int mode = -1;
    int phase = 0;
    int time = 0; // Milliseconds.
    int local = -1;
    std::uint32_t raceId = 0;
    std::uintptr_t session = 0;
    std::array<Driver, kDrivers> drivers{};
};

enum class DamageKind {
    None,    // The event carries no damage information.
    Exact,   // damage is a percentage of the victim's full health.
    Credit,  // Infer damage from the victim's health loss around this event.
    Estimated, // damage is an estimated percentage of the victim's full health.
};

struct Hit {
    int attacker = -1;
    int victim = -1;
    float weight = 1;
    bool wreck = false;
    bool count = true; // False when this event only identifies who wrecked a car or reports damage.
    DamageKind damageKind = DamageKind::None;
    float damage = 0;
    bool remainder = false; // More damage from the previous estimated hit between these drivers.
};

// A physics contact between the local car and another driver, seen by an online client.
struct Contact {
    int other = -1;
    float momentum = 0;    // The other driver's speed into the local car.
    float ownMomentum = 0; // The local driver's speed into the other car.
};

// Online clients only receive scoring events for hits they deal. This turns the
// client's own car contacts and the health lost around them into hits.
class ClientHits {
public:
    void Reset();
    void Observe(const Contact& contact, int time);
    // Returns the hits inferred from this snapshot.
    std::vector<Hit> Update(const Snapshot& snapshot);
    // Adjusts a scoring event received by the client. Returns false to drop it.
    bool Scoring(Hit& hit, int local, int time);
    bool Seen() const { return seen_; }

private:
    struct Crash {
        bool contact = false;
        int contactAt = 0;
        float momentum = 0;
        bool pending = false;
        int pendingAt = 0;
        float damage = 0;
        bool counted = true;
        bool hit = false;
        int hitAt = 0;
        float hitMomentum = 0;
        bool scored = false; // The previous hit came from a scoring event.
    };
    struct Side {
        std::array<Crash, kDrivers> crashes{};
    };
    void Start(Crash& crash, float damage, int time);
    void Attach(Side& side, int other, float damage, int time, std::vector<Hit>& out, bool received, int local);
    void Flush(Side& side, int time, std::vector<Hit>& out, bool received, int local);

    Side received_, dealt_;
    std::array<float, kDrivers> health_{};
    std::array<float, kDrivers> early_{};
    std::array<int, kDrivers> earlyAt_{};
    bool seen_ = false;
    bool started_ = false;
};

struct Notice {
    std::string title;
    std::string text;
    bool manual = false;
};

struct RivalView {
    int index = -1;
    bool manual = false;
    int received = 0;
    int dealt = 0;
    float progress = 0; // Damage dealt since this automatic rival was selected, in percent.
    float taken = 0;    // Damage received from this automatic rival since it was selected, in percent.
};

struct RivalResult {
    int index = -1;
    std::string name;
    bool manual = false;
    bool completed = false;
    bool failed = false;
    int position = 0;
    Status status = Status::Unknown;
    float dealtDamage = 0;
    float receivedDamage = 0;
    bool estimated = false;
    bool wreckedByPlayer = false;
    bool wreckedPlayer = false;
};

struct RaceResult {
    std::vector<RivalResult> rivals;
    int local = -1;
    int position = 0;
    Status status = Status::Unknown;
    std::uintptr_t session = 0;
    std::uint32_t raceId = 0;
};

bool SameName(const std::string& a, const std::string& b);
bool ValidName(const std::string& name);
std::string Trim(const std::string& s);
bool IsRacingMode(const Config& config, int mode);
void Normalize(Config& config);

class Tracker {
public:
    explicit Tracker(const Config& config = {});

    void SetConfig(const Config& config);
    const Config& Settings() const { return config_; }

    void Update(const Snapshot& snapshot);
    void Record(const Hit& hit);

    bool AddManual(const std::string& name, std::string& error);
    bool RemoveManual(const std::string& name);
    bool ClearManual();
    bool DismissAutomatic(int index);
    void ClearAutomatic();

    const Snapshot& Race() const { return race_; }
    bool Displayable() const;
    const std::vector<std::string>& Manual() const { return manual_; }
    std::vector<RivalView> Rivals() const;
    // Every rival of this race, including completed and failed automatic rivals.
    RaceResult Results() const;
    std::uint32_t Mask() const;
    std::uint32_t MinimapMask() const;
    // Records events from the same moment together, so one crash is judged as a whole.
    void BeginBatch() { batch_ = true; }
    void EndBatch();
    bool IsManual(const std::string& name) const;
    bool Failed(int index) const { return index >= 0 && index < kDrivers && slots_[index].failed; }
    bool Completed(int index) const { return index >= 0 && index < kDrivers && slots_[index].completed; }
    int Adjacent(int direction) const;

    void LoadManual(std::vector<std::string> names);
    std::vector<Notice> TakeNotices();
    std::uint64_t Generation() const { return generation_; }

private:
    struct Slot {
        std::string name;
        Status status = Status::Unknown;
        int received = 0, dealt = 0;
        float receivedWeight = 0, dealtWeight = 0;
        bool dismissed = false;
        bool wreckedByPlayer = false;
        bool wreckedPlayer = false;
        bool announced = false;
        bool completed = false;
        bool failed = false;
        float dealtDamage = 0, receivedDamage = 0;
        bool estimated = false;
        float health = -1;
        float pendingLoss = 0; // Uncredited health loss, kept briefly for a late event.
        int pendingAt = 0;
    };
    struct Credit {
        int index = -1; // The other driver involved.
        int until = 0;
        bool beforeSelection = false; // The hit happened before this driver became a rival.
    };
    struct Automatic {
        int index;
        int since;
        float progress = 0;
        float taken = 0;
        bool wreckedPlayer = false;
    };

    void ResetRace();
    void SelectAutomatic();
    void TrackHealth();
    void CreditDamage(int victim, int other, float amount, bool estimated, bool countToward = true);
    void Complete();
    float Score(int index) const;
    bool Eligible(int index) const;
    void Notify(std::string title, std::string text, bool manual);

    Config config_;
    Snapshot race_;
    std::array<Slot, kDrivers> slots_{};
    std::array<Credit, kDrivers> credits_{};
    // Whether the latest estimated hit with each driver came before they became a rival.
    std::array<bool, kDrivers> earlyReceived_{};
    std::array<bool, kDrivers> earlyDealt_{}; // Indexed by the victim.
    std::vector<std::string> manual_;
    std::vector<Automatic> automatic_;
    std::vector<Notice> notices_;
    std::uint64_t generation_ = 0;
    bool batch_ = false;
};

} // namespace rivals
