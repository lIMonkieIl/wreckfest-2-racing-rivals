#include "core.h"

#include <algorithm>
#include <cmath>

namespace rivals {
namespace {
char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool ValidIndex(int i) { return i >= 0 && i < kDrivers; }
bool OutOfRace(Status s) { return s == Status::Wrecked || s == Status::Out; }
constexpr int kCreditMs = 1000; // Health lost up to this long after a hit is credited to it.
constexpr int kEarlyMs = 400;   // Health lost shortly before a hit event arrived is credited too.
}

std::string Trim(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}

bool SameName(const std::string& a, const std::string& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return Lower(x) == Lower(y); });
}

bool ValidName(const std::string& name) {
    if (name.empty() || name.size() > 128 || Trim(name) != name) return false;
    return std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

bool IsRacingMode(const Config& c, int mode) {
    switch (mode) {
    case 0: return c.banger;
    case 4: return c.suicide;
    case 5: return c.waypoint;
    case 6: return c.gauntlet;
    case 7: return c.folk;
    case 8: return c.timeTrial;
    default: return false;
    }
}

void Normalize(Config& c) {
    c.manualLimit = std::clamp(c.manualLimit, 0, kMaxRivals);
    c.automaticLimit = std::clamp(c.automaticLimit, 0, kMaxRivals);
    c.minimumHits = std::clamp(c.minimumHits, 1, 20);
    c.holdSeconds = std::clamp(c.holdSeconds, 0, 120);
    c.completionDamage = std::clamp(c.completionDamage, 0, 100);
    if (!std::isfinite(c.panelX)) c.panelX = 0.02f;
    if (!std::isfinite(c.panelY)) c.panelY = 0.30f;
    if (!std::isfinite(c.scale)) c.scale = 1;
    for (int* k : {&c.menuKey, &c.panelKey, &c.automaticKey, &c.aheadKey, &c.behindKey, &c.summaryKey})
        if (!modkeys::Valid(*k)) *k = 0;
    c.panelX = std::clamp(c.panelX, 0.0f, 0.95f);
    c.panelY = std::clamp(c.panelY, 0.0f, 0.95f);
    c.scale = std::clamp(c.scale, 0.6f, 2.0f);
}

Tracker::Tracker(const Config& config) : config_(config) { Normalize(config_); }

void Tracker::ResetRace() {
    slots_ = {};
    credits_ = {};
    earlyReceived_ = {};
    earlyDealt_ = {};
    automatic_.clear();
    notices_.clear();
    ++generation_;
}

void Tracker::Notify(std::string title, std::string text, bool manual) {
    if (race_.limited) return;
    if (notices_.size() >= 12) notices_.erase(notices_.begin());
    notices_.push_back({std::move(title), std::move(text), manual});
}

std::vector<Notice> Tracker::TakeNotices() {
    std::vector<Notice> out;
    out.swap(notices_);
    return out;
}

void Tracker::SetConfig(const Config& config) {
    config_ = config;
    Normalize(config_);
    if (race_.active && (!config_.enabled || (race_.online && !config_.enableOnline) ||
                         !IsRacingMode(config_, race_.mode))) {
        ResetRace();
        race_ = {};
        return;
    }
    Complete();
    SelectAutomatic();
}

void Tracker::Update(const Snapshot& input) {
    if (input.replay) {
        // Keep the live race's rivals while a replay is playing.
        race_.hidden = true;
        race_.replay = true;
        notices_.clear();
        return;
    }
    if (!input.active || !config_.enabled || (input.online && !config_.enableOnline) ||
        !IsRacingMode(config_, input.mode) || !ValidIndex(input.local)) {
        if (race_.active) ResetRace();
        race_ = {};
        return;
    }

    const bool newRace =
        !race_.active || input.session != race_.session || input.raceId != race_.raceId ||
        input.mode != race_.mode || input.local != race_.local ||
        (race_.phase >= 3 && input.phase >= 1 && input.phase <= 2) ||
        (static_cast<long long>(race_.time) - input.time > 5000 && input.time < 5000);
    if (newRace) ResetRace();

    const auto previous = Rivals();
    race_ = input;
    for (int i = 0; i < kDrivers; ++i) {
        const auto& d = race_.drivers[i];
        auto& s = slots_[i];
        const std::string name = d.present ? d.name : std::string();
        if (s.name != name) {
            s = {};
            s.name = name;
            s.status = d.status;
            automatic_.erase(std::remove_if(automatic_.begin(), automatic_.end(),
                                            [i](const Automatic& a) { return a.index == i; }),
                             automatic_.end());
            credits_[i] = {};
            for (auto& credit : credits_)
                if (credit.index == i) credit = {};
        }
    }
    TrackHealth();

    if (!newRace) {
        for (const auto& r : previous) {
            const auto& d = race_.drivers[r.index];
            const auto& s = slots_[r.index];
            if (!d.present || d.name != s.name) continue;
            if (s.status != d.status) {
                if (d.status == Status::Wrecked) {
                    if (!r.manual && s.wreckedByPlayer && config_.completionDamage > 0) continue;
                    if (s.wreckedByPlayer) Notify("RIVAL WRECKED", d.name, r.manual);
                    else Notify("RIVAL OUT", d.name + " was wrecked", r.manual);
                } else if (d.status == Status::Out) {
                    Notify("RIVAL OUT", d.name + " is out of the race", r.manual);
                }
            }
        }
    }
    for (int i = 0; i < kDrivers; ++i) slots_[i].status = race_.drivers[i].status;
    if (race_.limited) notices_.clear();
    Complete();
    SelectAutomatic();
}

void Tracker::TrackHealth() {
    for (int i = 0; i < kDrivers; ++i) {
        const auto& d = race_.drivers[i];
        auto& s = slots_[i];
        auto& credit = credits_[i];
        if (credit.index >= 0 && race_.time > credit.until) credit = {};
        if (!d.present || d.health < 0) continue;
        if (s.health >= 0 && d.health < s.health) {
            const float loss = (s.health - d.health) * 100.0f;
            if (credit.index >= 0) {
                CreditDamage(i, credit.index, loss, true, !credit.beforeSelection);
            } else {
                if (race_.time - s.pendingAt > kEarlyMs || race_.time < s.pendingAt) s.pendingLoss = 0;
                s.pendingLoss += loss;
                s.pendingAt = race_.time;
            }
        }
        s.health = d.health;
    }
}

void Tracker::CreditDamage(int victim, int other, float amount, bool estimated, bool countToward) {
    if (!ValidIndex(other) || !std::isfinite(amount) || amount <= 0) return;
    amount = std::min(amount, 100.0f);
    auto& s = slots_[other];
    s.estimated = s.estimated || estimated;
    if (victim == race_.local) {
        s.receivedDamage += amount;
        if (!countToward) return;
        for (auto& a : automatic_)
            if (a.index == other) a.taken += amount;
        return;
    }
    s.dealtDamage += amount;
    if (!countToward) return;
    for (auto& a : automatic_)
        if (a.index == other) a.progress += amount;
}

void Tracker::EndBatch() {
    if (!batch_) return;
    batch_ = false;
    Complete();
    SelectAutomatic();
}

void Tracker::Complete() {
    if (batch_ || !race_.active || race_.replay || config_.completionDamage <= 0 || !config_.enableAutomatic)
        return;
    const float target = static_cast<float>(config_.completionDamage) - 0.001f;
    for (std::size_t n = 0; n < automatic_.size();) {
        const auto a = automatic_[n];
        auto& s = slots_[a.index];
        const auto& d = race_.drivers[a.index];
        const bool won = s.wreckedByPlayer || a.progress >= target;
        const bool lost = a.wreckedPlayer || a.taken >= target;
        if (!won && !lost) {
            ++n;
            continue;
        }
        // When both sides reach the target at the same moment, a wreck or the larger damage decides.
        bool failed = lost;
        if (won && lost) {
            if (s.wreckedByPlayer != a.wreckedPlayer) failed = a.wreckedPlayer;
            else failed = a.taken > a.progress;
        }
        automatic_.erase(automatic_.begin() + static_cast<std::ptrdiff_t>(n));
        if (failed) {
            s.failed = true;
            Notify("RIVAL FAILED", d.name, false);
            continue;
        }
        s.completed = true;
        // The wreck status can arrive one update before the event that names who caused it.
        const std::string out = d.name + " was wrecked";
        notices_.erase(std::remove_if(notices_.begin(), notices_.end(),
                                      [&](const Notice& x) { return !x.manual && x.text == out; }),
                       notices_.end());
        Notify("RIVAL COMPLETED", d.name, false);
    }
}

void Tracker::Record(const Hit& hit) {
    if (!race_.active || race_.replay || !ValidIndex(hit.attacker) || !ValidIndex(hit.victim) ||
        hit.attacker == hit.victim || race_.phase < 1 || race_.phase > 3)
        return;
    const int local = race_.local;
    if (hit.attacker != local && hit.victim != local) {
        // Another driver's hit ends any credit on that victim.
        if (hit.damageKind == DamageKind::Credit) {
            credits_[hit.victim] = {};
            slots_[hit.victim].pendingLoss = 0;
        }
        return;
    }
    const int other = hit.attacker == local ? hit.victim : hit.attacker;
    if (!race_.drivers[other].present) return;
    auto& s = slots_[other];
    if (hit.wreck && hit.attacker == local) s.wreckedByPlayer = true;
    if (hit.wreck && hit.victim == local) {
        s.wreckedPlayer = true;
        for (auto& a : automatic_)
            if (a.index == other) a.wreckedPlayer = true;
    }
    // Damage from the hit that selects a rival does not count toward completion or failure.
    const bool selected = std::any_of(automatic_.begin(), automatic_.end(),
                                      [other](const Automatic& a) { return a.index == other; });
    if (hit.damageKind == DamageKind::Exact) {
        CreditDamage(hit.victim, other, hit.damage, false);
    } else if (hit.damageKind == DamageKind::Estimated) {
        auto& early = (hit.victim == local ? earlyReceived_ : earlyDealt_)[other];
        if (!hit.remainder) early = !selected;
        CreditDamage(hit.victim, other, hit.damage, true, !early);
    } else if (hit.damageKind == DamageKind::Credit) {
        auto& v = slots_[hit.victim];
        if (race_.drivers[hit.victim].health < 0) {
            // Without health information, approximate from the reported hit strength.
            CreditDamage(hit.victim, other, 3.0f * std::clamp(hit.weight, 1.0f, 4.0f), true);
        } else {
            credits_[hit.victim] = {other, race_.time + kCreditMs, !selected};
            if (v.pendingLoss > 0 && race_.time >= v.pendingAt && race_.time - v.pendingAt <= kEarlyMs)
                CreditDamage(hit.victim, other, v.pendingLoss, true);
            v.pendingLoss = 0;
        }
    }
    if (!hit.count || !std::isfinite(hit.weight) || hit.weight <= 0) {
        if (hit.wreck || hit.damageKind != DamageKind::None) {
            Complete();
            SelectAutomatic();
        }
        return;
    }
    if (hit.attacker == local) {
        ++s.dealt;
        s.dealtWeight += hit.weight;
    } else {
        ++s.received;
        s.receivedWeight += hit.weight;
    }
    Complete();
    SelectAutomatic();
}

float Tracker::Score(int i) const {
    const auto& s = slots_[i];
    switch (config_.autoSource) {
    case AutoSource::Dealt: return s.dealtWeight;
    case AutoSource::Combined: return s.receivedWeight + s.dealtWeight;
    default: return s.receivedWeight;
    }
}

bool Tracker::Eligible(int i) const {
    if (!race_.active || !ValidIndex(i) || i == race_.local) return false;
    const auto& d = race_.drivers[i];
    if (!d.present || d.name.empty() || slots_[i].dismissed || slots_[i].completed || slots_[i].failed)
        return false;
    if (config_.ignoreTeammates && race_.teams && d.team >= 0 && d.team < 255 &&
        d.team == race_.drivers[race_.local].team)
        return false;
    for (const auto& r : Rivals())
        if (r.manual && r.index == i) return false;
    return true;
}

std::vector<RivalView> Tracker::Rivals() const {
    std::vector<RivalView> out;
    if (!race_.active) return out;
    auto add = [&](int i, bool manual, float progress = 0, float taken = 0) {
        out.push_back({i, manual, slots_[i].received, slots_[i].dealt, progress, taken});
    };
    const int limit = std::min(config_.manualLimit, static_cast<int>(manual_.size()));
    for (int m = 0; m < limit; ++m) {
        for (int i = 0; i < kDrivers; ++i) {
            const auto& d = race_.drivers[i];
            if (i != race_.local && d.present && SameName(d.name, manual_[m])) {
                add(i, true);
                break;
            }
        }
    }
    if (config_.enableAutomatic) {
        int count = 0;
        for (const auto& a : automatic_) {
            if (count >= config_.automaticLimit) break;
            const int i = a.index;
            if (!ValidIndex(i) || !race_.drivers[i].present) continue;
            if (std::any_of(out.begin(), out.end(), [i](const RivalView& r) { return r.index == i; }))
                continue;
            add(i, false, a.progress, a.taken);
            ++count;
        }
    }
    return out;
}

RaceResult Tracker::Results() const {
    RaceResult out;
    if (!race_.active) return out;
    const auto& me = race_.drivers[race_.local];
    out.local = race_.local;
    out.position = me.position;
    out.status = me.status;
    out.session = race_.session;
    out.raceId = race_.raceId;
    auto add = [&](int i, bool manual) {
        const auto& s = slots_[i];
        const auto& d = race_.drivers[i];
        RivalResult r;
        r.index = i;
        r.name = d.name;
        r.manual = manual;
        r.completed = !manual && s.completed;
        r.failed = !manual && s.failed;
        r.position = d.position;
        r.status = d.status;
        r.dealtDamage = s.dealtDamage;
        r.receivedDamage = s.receivedDamage;
        r.estimated = s.estimated;
        r.wreckedByPlayer = s.wreckedByPlayer;
        r.wreckedPlayer = s.wreckedPlayer;
        out.rivals.push_back(std::move(r));
    };
    const auto current = Rivals();
    for (const auto& r : current) add(r.index, r.manual);
    if (config_.enableAutomatic) {
        for (int i = 0; i < kDrivers; ++i) {
            if (!(slots_[i].completed || slots_[i].failed) || !race_.drivers[i].present) continue;
            if (std::any_of(current.begin(), current.end(), [i](const RivalView& r) { return r.index == i; }))
                continue;
            add(i, false);
        }
    }
    return out;
}

void Tracker::SelectAutomatic() {
    if (!race_.active || batch_) return;

    // Announce saved manual rivals once when they appear in a race.
    for (const auto& r : Rivals()) {
        auto& s = slots_[r.index];
        if (r.manual && !s.announced) {
            s.announced = true;
            Notify("NEW RIVAL", race_.drivers[r.index].name + "  (manual)", true);
        }
    }

    if (!config_.enableAutomatic || config_.automaticLimit == 0) {
        automatic_.clear();
        return;
    }

    automatic_.erase(std::remove_if(automatic_.begin(), automatic_.end(),
                                    [this](const Automatic& a) { return !Eligible(a.index); }),
                     automatic_.end());
    if (static_cast<int>(automatic_.size()) > config_.automaticLimit)
        automatic_.resize(static_cast<std::size_t>(config_.automaticLimit));

    std::vector<int> candidates;
    for (int i = 0; i < kDrivers; ++i) {
        if (!Eligible(i)) continue;
        const auto& d = race_.drivers[i];
        const auto& s = slots_[i];
        if (OutOfRace(d.status) || d.status == Status::Finished) continue;
        if (config_.completionDamage > 0 && (s.wreckedByPlayer || s.wreckedPlayer)) continue;
        int hits = s.received;
        if (config_.autoSource == AutoSource::Dealt) hits = s.dealt;
        else if (config_.autoSource == AutoSource::Combined) hits = s.received + s.dealt;
        if (hits < config_.minimumHits || Score(i) <= 0) continue;
        if (std::any_of(automatic_.begin(), automatic_.end(),
                        [i](const Automatic& a) { return a.index == i; }))
            continue;
        candidates.push_back(i);
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [this](int a, int b) { return Score(a) > Score(b); });

    auto announce = [&](int i) {
        auto& s = slots_[i];
        if (!s.announced) {
            s.announced = true;
            Notify("NEW RIVAL", race_.drivers[i].name + "  (automatic)", false);
        }
    };

    for (int i : candidates) {
        if (static_cast<int>(automatic_.size()) < config_.automaticLimit) {
            automatic_.push_back({i, race_.time});
            announce(i);
            continue;
        }
        int replace = -1;
        for (int a = 0; a < static_cast<int>(automatic_.size()); ++a) {
            const int current = automatic_[a].index;
            if (OutOfRace(race_.drivers[current].status)) {
                replace = a;
                break;
            }
        }
        if (replace < 0) {
            for (int a = 0; a < static_cast<int>(automatic_.size()); ++a) {
                const auto& current = automatic_[a];
                const long long held = static_cast<long long>(race_.time) - current.since;
                if (held < static_cast<long long>(config_.holdSeconds) * 1000) continue;
                if (Score(i) < Score(current.index) * 1.25f || Score(i) <= Score(current.index)) continue;
                if (replace < 0 || Score(current.index) < Score(automatic_[replace].index)) replace = a;
            }
        }
        if (replace >= 0) {
            automatic_[replace] = {i, race_.time};
            announce(i);
        }
    }
}

bool Tracker::IsManual(const std::string& name) const {
    return std::any_of(manual_.begin(), manual_.end(),
                       [&](const std::string& n) { return SameName(n, name); });
}

bool Tracker::AddManual(const std::string& input, std::string& error) {
    const auto name = Trim(input);
    if (!ValidName(name)) {
        error = "Enter a driver name.";
        return false;
    }
    if (IsManual(name)) {
        error = name + " is already a manual rival.";
        return false;
    }
    if (race_.active && SameName(name, race_.drivers[race_.local].name)) {
        error = "You cannot choose yourself as a rival.";
        return false;
    }
    if (static_cast<int>(manual_.size()) >= config_.manualLimit) {
        error = config_.manualLimit == 0
                    ? "Manual rivals are disabled. Increase the manual limit in the Racing Rivals settings."
                    : "Manual rival limit reached. Remove a saved rival or increase the limit.";
        return false;
    }
    manual_.push_back(name);
    for (int i = 0; i < kDrivers; ++i) {
        if (race_.active && race_.drivers[i].present && SameName(race_.drivers[i].name, name))
            slots_[i].announced = false;
    }
    error.clear();
    SelectAutomatic();
    return true;
}

bool Tracker::RemoveManual(const std::string& name) {
    const auto old = manual_.size();
    manual_.erase(std::remove_if(manual_.begin(), manual_.end(),
                                 [&](const std::string& n) { return SameName(n, name); }),
                  manual_.end());
    if (old == manual_.size()) return false;
    // Removing a manual rival also prevents it from immediately becoming automatic.
    for (int i = 0; i < kDrivers; ++i)
        if (SameName(slots_[i].name, name)) slots_[i].dismissed = true;
    SelectAutomatic();
    return true;
}

bool Tracker::ClearManual() {
    if (manual_.empty()) return false;
    for (const auto& name : manual_)
        for (int i = 0; i < kDrivers; ++i)
            if (SameName(slots_[i].name, name)) slots_[i].dismissed = true;
    manual_.clear();
    SelectAutomatic();
    return true;
}

bool Tracker::DismissAutomatic(int index) {
    const auto it = std::find_if(automatic_.begin(), automatic_.end(),
                                 [index](const Automatic& a) { return a.index == index; });
    if (it == automatic_.end()) return false;
    slots_[index].dismissed = true;
    automatic_.erase(it);
    SelectAutomatic();
    return true;
}

void Tracker::ClearAutomatic() {
    for (int i = 0; i < kDrivers; ++i) {
        auto& s = slots_[i];
        s.received = s.dealt = 0;
        s.receivedWeight = s.dealtWeight = 0;
        s.dismissed = false;
    }
    automatic_.clear();
}

void Tracker::LoadManual(std::vector<std::string> names) {
    manual_.clear();
    for (auto& n : names) {
        n = Trim(n);
        if (ValidName(n) && !IsManual(n) && manual_.size() < 100) manual_.push_back(n);
    }
    SelectAutomatic();
}

bool Tracker::Displayable() const {
    return race_.active && !race_.hidden && !race_.replay && !race_.limited && config_.enabled;
}

std::uint32_t Tracker::Mask() const {
    std::uint32_t mask = 0;
    if (!Displayable()) return mask;
    for (const auto& r : Rivals())
        if (race_.drivers[r.index].visible) mask |= 1u << r.index;
    return mask;
}

std::uint32_t Tracker::MinimapMask() const {
    std::uint32_t mask = 0;
    if (!Displayable() || !config_.minimapMarkers) return mask;
    for (const auto& r : Rivals())
        if (race_.drivers[r.index].status == Status::Racing || race_.drivers[r.index].status == Status::Unknown)
            mask |= 1u << r.index;
    return mask;
}

int Tracker::Adjacent(int direction) const {
    if (!Displayable() || !ValidIndex(race_.local)) return -1;
    const int own = race_.drivers[race_.local].position;
    if (own <= 0) return -1;
    int best = -1;
    for (int i = 0; i < kDrivers; ++i) {
        const auto& d = race_.drivers[i];
        if (i == race_.local || !d.present || d.position <= 0 || d.name.empty()) continue;
        if (d.status != Status::Racing) continue;
        if (direction < 0 ? d.position >= own : d.position <= own) continue;
        if (best < 0 || (direction < 0 ? d.position > race_.drivers[best].position
                                       : d.position < race_.drivers[best].position))
            best = i;
    }
    return best;
}

namespace {
constexpr float kHitMomentum = 2.5f; // The game's own threshold for a scoring hit.
constexpr int kContactMs = 1000;     // Health lost up to this long after a contact belongs to it.
constexpr int kSettleMs = 200;       // Health lost in this time is gathered into one hit.
constexpr int kRepeatMs = 600;       // A weaker contact this soon after a hit is the same crash.
bool Within(int now, int then, int span) { return now >= then && now - then <= span; }
}

void ClientHits::Reset() { *this = {}; }

void ClientHits::Observe(const Contact& contact, int time) {
    if (!ValidIndex(contact.other)) return;
    seen_ = true;
    auto note = [&](Crash& crash, float momentum) {
        if (!std::isfinite(momentum)) return;
        if (!crash.contact || !Within(time, crash.contactAt, kContactMs) || momentum >= crash.momentum) {
            crash.momentum = momentum;
            crash.contactAt = time;
        }
        crash.contact = true;
        if (crash.pending && momentum >= kHitMomentum) crash.counted = true;
    };
    note(received_.crashes[contact.other], contact.momentum);
    note(dealt_.crashes[contact.other], contact.ownMomentum);
}

void ClientHits::Start(Crash& crash, float damage, int time) {
    crash.pending = true;
    crash.pendingAt = time;
    crash.damage = damage;
    crash.counted = crash.momentum >= kHitMomentum;
}

void ClientHits::Attach(Side& side, int other, float damage, int time, std::vector<Hit>& out, bool received,
                        int local) {
    auto& crash = side.crashes[other];
    if (crash.pending) {
        crash.damage += damage;
        return;
    }
    if (crash.scored && Within(time, crash.hitAt, kCreditMs)) return;
    crash.scored = false;
    if (crash.hit && Within(time, crash.hitAt, kRepeatMs) && crash.momentum <= crash.hitMomentum) {
        // More damage from the same crash.
        out.push_back({received ? other : local, received ? local : other, 0, false, false,
                       DamageKind::Estimated, damage, true});
        return;
    }
    Start(crash, damage, time);
}

void ClientHits::Flush(Side& side, int time, std::vector<Hit>& out, bool received, int local) {
    for (int i = 0; i < kDrivers; ++i) {
        auto& crash = side.crashes[i];
        if (crash.contact && !Within(time, crash.contactAt, kContactMs)) crash.contact = false;
        if (!crash.pending || (time >= crash.pendingAt && time - crash.pendingAt < kSettleMs)) continue;
        crash.pending = false;
        const float damage = std::min(crash.damage, 100.0f);
        out.push_back({received ? i : local, received ? local : i, crash.counted ? damage : 0, false,
                       crash.counted, DamageKind::Estimated, damage});
        if (crash.counted) {
            crash.hit = true;
            crash.hitAt = time;
            crash.hitMomentum = crash.momentum;
        }
        crash.contact = false;
        crash.momentum = 0;
        crash.damage = 0;
    }
}

std::vector<Hit> ClientHits::Update(const Snapshot& s) {
    std::vector<Hit> out;
    if (!s.active || s.replay || !ValidIndex(s.local)) return out;
    const int now = s.time;
    const int local = s.local;
    if (!started_) {
        health_.fill(-1);
        started_ = true;
    }
    auto recent = [&](const Crash& crash) { return crash.contact && Within(now, crash.contactAt, kContactMs); };

    for (int i = 0; i < kDrivers; ++i) {
        const auto& d = s.drivers[i];
        if (!d.present) {
            health_[i] = -1;
            early_[i] = 0;
            received_.crashes[i] = {};
            dealt_.crashes[i] = {};
            continue;
        }
        if (d.health < 0) {
            health_[i] = -1;
            continue;
        }
        float loss = health_[i] >= 0 && d.health < health_[i] ? (health_[i] - d.health) * 100.0f : 0;
        if (loss < 0.01f) loss = 0;
        health_[i] = d.health;
        if (!Within(now, earlyAt_[i], kEarlyMs)) early_[i] = 0;
        if (loss <= 0 && early_[i] <= 0) continue;

        Side& side = i == local ? received_ : dealt_;
        int other = -1;
        if (i == local) {
            for (int j = 0; j < kDrivers; ++j) {
                const auto& crash = received_.crashes[j];
                if (j == local || !s.drivers[j].present) continue;
                if (crash.pending) {
                    other = j;
                    break;
                }
                const bool following = crash.hit && Within(now, crash.hitAt, kRepeatMs);
                if (!recent(crash) && !following) continue;
                if (other < 0 || crash.momentum > received_.crashes[other].momentum) other = j;
            }
        } else {
            const auto& crash = dealt_.crashes[i];
            if (crash.pending || recent(crash) || (crash.hit && Within(now, crash.hitAt, kRepeatMs))) other = i;
        }
        if (other < 0) {
            if (loss > 0) {
                early_[i] += loss;
                earlyAt_[i] = now;
            }
            continue;
        }
        loss += early_[i];
        early_[i] = 0;
        Attach(side, other, loss, now, out, i == local, local);
    }

    // Without health information, a strong contact counts as a hit by itself.
    auto fallback = [&](Side& side, int other, int victim) {
        auto& crash = side.crashes[other];
        if (s.drivers[victim].health >= 0 || !recent(crash) || crash.pending || crash.momentum < kHitMomentum)
            return;
        if (crash.hit && Within(now, crash.hitAt, kRepeatMs)) return;
        if (crash.scored && Within(now, crash.hitAt, kCreditMs)) return;
        Start(crash, 3.0f, now);
    };
    for (int i = 0; i < kDrivers; ++i) {
        if (i == local || !s.drivers[i].present) continue;
        fallback(received_, i, local);
        fallback(dealt_, i, i);
    }
    Flush(received_, now, out, true, local);
    Flush(dealt_, now, out, false, local);
    return out;
}

bool ClientHits::Scoring(Hit& hit, int local, int time) {
    if (!seen_) {
        // Contacts have not been seen yet, so the scoring event is the only source.
        const bool received = hit.victim == local;
        if (received || hit.attacker == local) {
            const int other = received ? hit.attacker : hit.victim;
            if (ValidIndex(other)) {
                auto& crash = (received ? received_ : dealt_).crashes[other];
                crash.hit = true;
                crash.hitAt = time;
                crash.hitMomentum = 0;
                crash.scored = true;
            }
        }
        return true;
    }
    hit.count = false;
    hit.damageKind = DamageKind::None;
    return hit.wreck;
}

} // namespace rivals
