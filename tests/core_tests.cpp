#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>

#include "core.h"
#include "platform.h"

using namespace rivals;

int checks = 0;
#define CHECK(condition) do { ++checks; if (!(condition)) { \
    std::fprintf(stderr, "Failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); std::exit(1); } } while (0)

Snapshot Race(bool online = false) {
    Snapshot s;
    s.active = true;
    s.online = online;
    s.mode = 0;
    s.phase = 3;
    s.time = 1000;
    s.local = 0;
    s.raceId = 1;
    s.session = 100;
    for (int i = 0; i < 10; ++i) {
        auto& d = s.drivers[i];
        d.present = true;
        d.name = "Driver " + std::to_string(i);
        d.position = i + 1;
        d.status = Status::Racing;
        d.health = 1;
    }
    return s;
}

int Count(const Tracker& t, bool manual) {
    int n = 0;
    for (const auto& r : t.Rivals())
        if (r.manual == manual) ++n;
    return n;
}
bool Has(const Tracker& t, int index, bool manual) {
    for (const auto& r : t.Rivals())
        if (r.index == index && r.manual == manual) return true;
    return false;
}

int main(int argc, char** argv) {
    const std::filesystem::path dir = argc > 1 ? argv[1] : "core-test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    InitLog(dir);

    for (bool online : {false, true}) {
        CHECK(Config{}.manualLimit == 2 && Config{}.automaticLimit == 1 && kMaxRivals == 5);
        Config three;
        three.manualLimit = three.automaticLimit = 3;
        Tracker t(three);
        auto s = Race(online);
        t.Update(s);
        std::string error;
        CHECK(t.AddManual("Driver 1", error));
        CHECK(t.AddManual("Driver 2", error));
        CHECK(t.AddManual("Driver 3", error));
        CHECK(!t.AddManual("Driver 4", error));
        CHECK(!t.AddManual("driver 1", error));
        CHECK(!t.AddManual("Driver 0", error));
        CHECK(!t.AddManual("   ", error));

        t.Record({1, 0, 10, false, true}); // Manual rival is not duplicated.
        for (int i = 4; i <= 7; ++i) t.Record({i, 0, static_cast<float>(i), false, true});
        CHECK(Count(t, true) == 3);
        CHECK(Count(t, false) == 3);
        CHECK(Has(t, 4, false) && Has(t, 5, false) && Has(t, 6, false));

        // Replacements wait for the hold time.
        t.Record({7, 0, 20, false, true});
        CHECK(!Has(t, 7, false));
        s.time += 11000;
        t.Update(s);
        CHECK(Has(t, 7, false) && !Has(t, 4, false));

        // Invalid and unrelated hits are ignored.
        t.Record({0, 0, 5, false, true});
        t.Record({-1, 0, 5, false, true});
        t.Record({8, 9, 5, false, true});
        CHECK(!Has(t, 8, false));

        Config c = t.Settings();
        c.manualLimit = 1;
        c.automaticLimit = 2;
        t.SetConfig(c);
        CHECK(Count(t, true) == 1 && Count(t, false) == 2);
        CHECK(t.Manual().size() == 3);
        c.manualLimit = 3;
        t.SetConfig(c);
        CHECK(Count(t, true) == 3);

        // A replay hides rivals without clearing them.
        Snapshot replay;
        replay.replay = true;
        t.Update(replay);
        CHECK(t.Mask() == 0);
        t.Update(s);
        CHECK(Count(t, false) == 2);

        s.limited = true;
        t.Update(s);
        CHECK(t.Mask() == 0 && !t.Displayable());
        s.limited = false;
        s.drivers[1].visible = false;
        t.Update(s);
        CHECK((t.Mask() & (1u << 1)) == 0);
        s.drivers[1].visible = true;
        t.Update(s);

        // A new race clears automatic rivals and retains manual ones.
        ++s.raceId;
        s.time = 0;
        t.Update(s);
        CHECK(Count(t, false) == 0 && Count(t, true) == 3);

        t.Record({5, 0, 2, false, true});
        CHECK(Has(t, 5, false));
        s.drivers[5].name = "Replacement driver";
        t.Update(s);
        CHECK(!Has(t, 5, false));

        t.Record({6, 0, 2, false, true});
        CHECK(t.DismissAutomatic(6));
        t.Record({6, 0, 2, false, true});
        CHECK(!Has(t, 6, false));

        t.TakeNotices();
        t.Record({0, 1, 0, true, false});
        s.drivers[1].status = Status::Wrecked;
        t.Update(s);
        bool wrecked = false;
        for (const auto& n : t.TakeNotices())
            if (n.title == "RIVAL WRECKED") wrecked = true;
        CHECK(wrecked);

        // Restart detected by returning to countdown.
        t.Record({8, 0, 2, false, true});
        s.phase = 2;
        t.Update(s);
        CHECK(Count(t, false) == 0);

        // Derby modes leave the game's rivals alone.
        for (int mode : {1, 2, 3, 9, 10, 255}) {
            s.mode = mode;
            t.Update(s);
            CHECK(!t.Race().active && t.Mask() == 0);
            CHECK(t.Manual().size() == 3);
        }
        s.mode = 7;
        s.phase = 3;
        t.Update(s);
        CHECK(t.Race().active);
        c = t.Settings();
        c.enableOnline = false;
        t.SetConfig(c);
        CHECK(t.Race().active == !online);

        t.Update(Snapshot{});
        CHECK(!t.Race().active && t.Manual().size() == 3);
    }

    {
        Config c;
        c.automaticLimit = 0;
        Tracker t(c);
        auto s = Race();
        t.Update(s);
        t.Record({2, 0, 1, false, true});
        CHECK(t.Rivals().empty());
        s.drivers[0].position = 3;
        s.drivers[1].position = 1;
        s.drivers[2].position = 2;
        s.drivers[3].position = 4;
        t.Update(s);
        CHECK(t.Adjacent(-1) == 2);
        CHECK(t.Adjacent(1) == 3);

        c.automaticLimit = 3;
        c.autoSource = AutoSource::Dealt;
        t.SetConfig(c);
        t.Record({0, 4, 1, false, true});
        CHECK(Has(t, 4, false) && !Has(t, 2, false));

        c.autoSource = AutoSource::Combined;
        t.SetConfig(c);
        CHECK(Has(t, 2, false));
        t.ClearAutomatic();
        CHECK(t.Rivals().empty());

        s.mode = 6;
        s.teams = true;
        s.drivers[0].team = 1;
        s.drivers[3].team = 1;
        t.Update(s);
        t.Record({3, 0, 1, false, true});
        CHECK(!Has(t, 3, false));
    }

    {
        Config c;
        c.manualLimit = 5;
        c.automaticLimit = 2;
        c.autoSource = AutoSource::Combined;
        c.menuKey = VK_F8;
        c.completionDamage = 35;
        c.startupNotice = StartupNotice::FailuresOnly;
        c.summaryKey = 'O';
        c.panelX = 0.123f;
        const auto path = dir / "RacingRivals.ini";
        {
            std::ofstream f(path);
            f << "; keep this comment\n[Rivals]\nManualLimit=3\n";
        }
        std::string error;
        CHECK(SaveConfig(path, c, error));
        const auto loaded = LoadConfig(path);
        CHECK(loaded.manualLimit == 5 && loaded.automaticLimit == 2);
        CHECK(loaded.autoSource == AutoSource::Combined && loaded.menuKey == VK_F8);
        CHECK(loaded.completionDamage == 35 && loaded.startupNotice == StartupNotice::FailuresOnly);
        CHECK(loaded.summaryKey == 'O' && std::abs(loaded.panelX - 0.123f) < 0.0005f);
        std::ifstream f(path);
        std::string first;
        std::getline(f, first);
        CHECK(first.starts_with("; keep this comment"));
        f.close();
        {
            std::ofstream bad(path);
            bad << "[Rivals]\nManualLimit=99\nAutomaticLimit=2.5\n[General]\nEnableOnline=invalid\n";
        }
        const auto invalid = LoadConfig(path);
        CHECK(invalid.manualLimit == 5 && invalid.automaticLimit == 1 && !invalid.enableOnline);
        {
            std::ofstream old(path);
            old << "[Rivals]\nManualLimit=4\nAutomaticLimit=-2\n[Controls]\nMenu=Ctrl+Shift+W\nTogglePanel=shift+f7\n";
        }
        auto edited = LoadConfig(path);
        CHECK(edited.manualLimit == 4 && edited.automaticLimit == 0);
        CHECK(edited.menuKey == DefaultBinding('W') && edited.panelKey == (VK_F7 | modkeys::kShift));
        edited.aheadKey = 0;
        edited.behindKey = VK_SPACE | modkeys::kAlt;
        CHECK(SaveConfig(path, edited, error));
        const auto again = LoadConfig(path);
        CHECK(again.menuKey == DefaultBinding('W') && again.aheadKey == 0 && again.behindKey == edited.behindKey);
        CHECK(KeyName(again.menuKey) == "Ctrl+Shift+W" && KeyName(again.aheadKey) == "None");

        const auto manual = dir / "ManualRivals.txt";
        std::vector<std::string> names{"Alex", "\xC3\x89mile", "Driver=3"};
        CHECK(SaveManualRivals(manual, names, error));
        std::vector<std::string> read;
        CHECK(LoadManualRivals(manual, read) && read == names);
        Tracker restarted;
        restarted.LoadManual(read);
        auto s = Race();
        s.drivers[4].name = "Alex";
        restarted.Update(s);
        CHECK(Has(restarted, 4, true));
        CHECK(SaveManualRivals(manual, {}, error));
        CHECK(LoadManualRivals(manual, read) && read.empty());
    }
    {
        auto exact = [](int a, int v, float damage) { return Hit{a, v, damage, false, true, DamageKind::Exact, damage}; };
        Tracker t;
        auto s = Race();
        t.Update(s);
        std::string error;
        CHECK(t.Settings().completionDamage == 20);
        CHECK(t.AddManual("Driver 1", error));
        t.Record(exact(0, 2, 30)); // Dealt before selection does not count toward completion.
        t.Record(exact(2, 0, 5));
        CHECK(Has(t, 2, false));
        auto progress = [&](int i) {
            for (const auto& r : t.Rivals()) if (r.index == i) return r.progress;
            return -1.0f;
        };
        CHECK(progress(2) == 0);
        t.Record(exact(0, 2, 12));
        CHECK(progress(2) == 12);
        t.TakeNotices();
        t.Record({0, 2, 0, false, false, DamageKind::Exact, 8});
        CHECK(!Has(t, 2, false) && t.Completed(2));
        const auto notices = t.TakeNotices();
        CHECK(notices.size() == 1 && notices[0].title == "RIVAL COMPLETED");
        t.Record(exact(2, 0, 10));
        t.ClearAutomatic();
        t.Record(exact(2, 0, 10));
        CHECK(!Has(t, 2, false)); // Completed rivals stay excluded for the race.

        t.Record(exact(3, 0, 4));
        t.Record({0, 3, 5, true, false});
        CHECK(t.Completed(3) && !Has(t, 3, false));

        t.Record(exact(0, 1, 50));
        t.Record(exact(1, 0, 7));
        t.Record({1, 0, 5, true, false});
        CHECK(Has(t, 1, true) && !t.Completed(1));

        const auto results = t.Results();
        CHECK(results.rivals.size() == 3 && results.position == 1);
        const auto& manual = results.rivals[0];
        CHECK(manual.index == 1 && manual.manual && manual.dealtDamage == 50 && manual.receivedDamage == 7);
        CHECK(manual.wreckedPlayer && !manual.wreckedByPlayer && !manual.estimated);
        CHECK(results.rivals[1].index == 2 && results.rivals[1].completed && results.rivals[1].dealtDamage == 50);
        CHECK(results.rivals[1].receivedDamage == 25);
        CHECK(results.rivals[2].index == 3 && results.rivals[2].wreckedByPlayer);

        ++s.raceId;
        t.Update(s);
        CHECK(!t.Completed(2));
        CHECK(t.Results().rivals.size() == 1 && t.Results().rivals[0].dealtDamage == 0);

        Config off = t.Settings();
        off.completionDamage = 0;
        t.SetConfig(off);
        t.Record(exact(4, 0, 3));
        t.Record(exact(0, 4, 60));
        t.Record({0, 4, 5, true, false});
        CHECK(Has(t, 4, false) && !t.Completed(4));
    }
    {
        // Remote clients estimate damage from health lost around scoring events.
        Tracker t;
        auto s = Race(true);
        t.Update(s);
        auto credit = [](int a, int v) { return Hit{a, v, 2, false, true, DamageKind::Credit, 0}; };
        t.Record(credit(5, 0));
        CHECK(Has(t, 5, false));
        s.time += 100;
        s.drivers[0].health = 0.9f;
        s.drivers[5].health = 0.94f; // Lost just before the event arrives.
        t.Update(s);
        t.Record(credit(0, 5));
        auto results = t.Results();
        CHECK(results.rivals.size() == 1 && results.rivals[0].estimated);
        CHECK(std::abs(results.rivals[0].receivedDamage - 10) < 0.01f);
        CHECK(std::abs(results.rivals[0].dealtDamage - 6) < 0.01f);
        CHECK(std::abs(t.Rivals()[0].progress - 6) < 0.01f);
        CHECK(t.Rivals()[0].taken == 0); // The hit that selected the rival does not count.
        t.Record(credit(6, 5));
        s.time += 100;
        s.drivers[5].health = 0.8f;
        t.Update(s);
        CHECK(std::abs(t.Results().rivals[0].dealtDamage - 6) < 0.01f);
        s.time += 2000;
        t.Record(credit(0, 5));
        s.time += 100;
        s.drivers[5].health = 0.6f;
        t.Update(s);
        CHECK(t.Completed(5));
    }
    {
        // Online clients infer hits from their own car contacts and lost health.
        Tracker t;
        ClientHits client;
        auto s = Race(true);
        std::vector<Hit> hits;
        auto step = [&](int ms) {
            s.time += ms;
            t.Update(s);
            hits = client.Update(s);
            t.BeginBatch();
            for (const auto& h : hits) t.Record(h);
            t.EndBatch();
        };
        step(0);
        Hit scoring{0, 3, 2, false, true, DamageKind::Credit, 0};
        CHECK(client.Scoring(scoring, 0, s.time) && scoring.count); // Fallback before any contact.
        step(2000);

        // Damage without a contact is ignored.
        s.drivers[0].health = 0.95f;
        step(100);
        step(1000);
        CHECK(hits.empty() && Count(t, false) == 0);

        // A contact without damage is ignored.
        client.Observe({2, 8, 1}, s.time);
        step(100);
        step(1500);
        CHECK(hits.empty() && Count(t, false) == 0);

        client.Observe({4, 10, 1}, s.time);
        s.drivers[0].health = 0.85f;
        step(16);
        CHECK(hits.empty());
        s.drivers[0].health = 0.75f;
        step(100);
        CHECK(hits.empty());
        step(100);
        CHECK(hits.size() == 1 && hits[0].attacker == 4 && hits[0].victim == 0 && hits[0].count);
        CHECK(std::abs(hits[0].damage - 20) < 0.01f && hits[0].damageKind == DamageKind::Estimated);
        CHECK(Has(t, 4, false) && t.Rivals()[0].received == 1 && t.Rivals()[0].taken == 0);

        // The rest of the same crash is not a new hit and does not fail the rival.
        s.drivers[0].health = 0.5f;
        step(100);
        CHECK(hits.size() == 1 && !hits[0].count && hits[0].remainder);
        CHECK(Has(t, 4, false) && t.Rivals()[0].taken == 0 && t.Rivals()[0].received == 1);
        CHECK(t.Results().rivals[0].estimated && std::abs(t.Results().rivals[0].receivedDamage - 45) < 0.01f);

        scoring = {0, 4, 2, false, true, DamageKind::Credit, 0};
        CHECK(!client.Scoring(scoring, 0, s.time));
        scoring = {0, 4, 5, true, true, DamageKind::Credit, 0};
        CHECK(client.Scoring(scoring, 0, s.time) && !scoring.count && scoring.damageKind == DamageKind::None);

        // Health lost just before the contact is seen still belongs to it.
        step(2000);
        s.drivers[4].health = 0.9f;
        step(16);
        client.Observe({4, 1, 12}, s.time + 16);
        step(16);
        step(200);
        CHECK(hits.size() == 1 && hits[0].attacker == 0 && hits[0].victim == 4 && hits[0].count);
        CHECK(std::abs(t.Rivals()[0].progress - 10) < 0.01f);

        // A slow contact reports damage without counting as a hit.
        step(2000);
        client.Observe({6, 1, 1}, s.time);
        s.drivers[0].health = 0.45f;
        step(16);
        step(200);
        CHECK(hits.size() == 1 && hits[0].attacker == 6 && !hits[0].count);
        CHECK(!Has(t, 6, false));

        // A later crash with the rival counts toward failure.
        step(2000);
        client.Observe({4, 10, 1}, s.time);
        s.drivers[0].health = 0.2f;
        step(16);
        step(200);
        CHECK(t.Failed(4));

        client.Reset();
        CHECK(!client.Seen());
        for (auto& d : s.drivers) d.health = -1;
        client.Update(s);
        client.Observe({7, 6, 0}, s.time);
        client.Update(s);
        s.time += 200;
        hits = client.Update(s);
        CHECK(hits.size() == 1 && hits[0].attacker == 7 && hits[0].count);
    }
    {
        // Rivals outside the camera view are still listed and announced.
        Tracker t;
        auto s = Race();
        for (auto& d : s.drivers) d.visible = false;
        t.Update(s);
        t.Record({4, 0, 2, false, true});
        CHECK(Has(t, 4, false) && t.Mask() == 0 && t.MinimapMask() == (1u << 4));
        const auto notices = t.TakeNotices();
        CHECK(notices.size() == 1 && notices[0].title == "NEW RIVAL");
        CHECK(t.Results().rivals.size() == 1);
        CHECK(t.Adjacent(1) == 1);
        Config c = t.Settings();
        c.minimapMarkers = false;
        t.SetConfig(c);
        CHECK(t.MinimapMask() == 0);
        const auto path = dir / "minimap.ini";
        std::string error;
        CHECK(SaveConfig(path, c, error) && !LoadConfig(path).minimapMarkers);
    }
    {
        auto exact = [](int a, int v, float damage) { return Hit{a, v, damage, false, true, DamageKind::Exact, damage}; };
        Config c;
        c.automaticLimit = 1;
        Tracker t(c);
        auto s = Race();
        t.Update(s);
        std::string error;
        CHECK(t.AddManual("Driver 1", error));
        t.Record(exact(1, 0, 2));
        t.Record(exact(1, 0, 80));
        t.Record({1, 0, 5, true, false});
        CHECK(Has(t, 1, true) && !t.Failed(1)); // Manual rivals cannot fail.

        t.Record(exact(2, 0, 30)); // Damage taken before selection does not count.
        t.Record(exact(3, 0, 5));
        auto taken = [&](int i) {
            for (const auto& r : t.Rivals()) if (r.index == i) return r.taken;
            return -1.0f;
        };
        CHECK(Has(t, 2, false) && !Has(t, 3, false) && taken(2) == 0);
        t.Record(exact(2, 0, 15));
        CHECK(taken(2) == 15);
        t.TakeNotices();
        t.Record(exact(2, 0, 5));
        CHECK(t.Failed(2) && !t.Completed(2) && !Has(t, 2, false) && Has(t, 3, false));
        auto notices = t.TakeNotices();
        CHECK(!notices.empty() && notices[0].title == "RIVAL FAILED");
        t.Record(exact(2, 0, 10));
        CHECK(!Has(t, 2, false));
        bool listed = false;
        for (const auto& r : t.Results().rivals)
            if (r.index == 2) listed = r.failed && !r.completed && r.receivedDamage == 60;
        CHECK(listed);

        // One crash that reaches the target both ways is decided by the larger damage.
        t.BeginBatch();
        t.Record(exact(3, 0, 22));
        t.Record(exact(0, 3, 30));
        CHECK(!t.Failed(3) && !t.Completed(3));
        t.EndBatch();
        CHECK(t.Completed(3) && !t.Failed(3));

        t.Record(exact(4, 0, 3));
        t.BeginBatch();
        t.Record(exact(4, 0, 30));
        t.Record(exact(0, 4, 21));
        t.EndBatch();
        CHECK(t.Failed(4));

        t.Record(exact(5, 0, 3));
        t.Record({5, 0, 5, true, false});
        CHECK(t.Failed(5));

        ++s.raceId;
        t.Update(s);
        CHECK(!t.Failed(2));
        c.completionDamage = 0;
        t.SetConfig(c);
        t.Record(exact(2, 0, 3));
        t.Record(exact(2, 0, 50));
        CHECK(Has(t, 2, false) && !t.Failed(2));
    }
    std::printf("%d core checks passed.\n", checks);
    return 0;
}
